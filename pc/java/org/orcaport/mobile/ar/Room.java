package org.orcaport.mobile.ar;

import java.awt.image.BufferedImage;
import java.io.*;
import java.util.concurrent.*;
import java.util.regex.*;
import javax.imageio.ImageIO;
import org.orcaport.mobile.engine.Console;
import org.orcaport.mobile.engine.Native;

/**
 * OrcaSlicer AR on a PC: the room in the headset, and the console for what has no panel there yet (loading, slicing, undo).
 * What the hands do becomes the same engine commands as in the headset's app (ArActivity.onRoom, PrepareScreen in the engine).
 *   java ... Room <resources> <data folder> <controller models> <egl, glx or ""> [model to load]
 * Besides the engine's commands: room.picture {"path":"x.png"}, both eyes of the next frame.
 */
public final class Room extends Console {
    private static native void nativeStop();
    private static native void nativePicture(String path);
    private native String nativeRun(String models, String graphics);

    private final ExecutorService engine = Executors.newSingleThreadExecutor();      // one command after the other, never on the frame's thread
    private final String models, graphics, file;
    private int plate = -1;
    private volatile boolean typed = false;
    private Room(String models, String graphics, String file) { this.models = models; this.graphics = graphics; this.file = file; }

    public static void main(String[] a) throws IOException {
        Native.load();                                 // the next library needs its names
        System.loadLibrary("orcaar"); new Room(a[2], a[3], a.length > 4 ? a[4] : null).talk(a[0], a[1]);
    }

    @Override protected void ready() {
        Thread t = new Thread(() -> {
            String error = nativeRun(models, graphics);
            say("event room {\"state\":\"" + (error == null ? "ended" : "none") + "\",\"why\":" + quoted(error == null ? "" : error) + "}");
            engine.submit(Room::end);                  // after what is still to be done
        }, "room");
        t.start();
        if (file != null) engine.submit(() -> command("project.load", "{\"paths\":[" + quoted(new File(file).getAbsolutePath()) + "]}"));
    }

    /** A question about something a hand did: nobody typed it, so the next input line is no answer. The engine takes its default. */
    @Override public String onAsk(String json) { if (typed) return super.onAsk(json); say("event asked " + json); return "{}"; }

    @Override protected String run(String command, String json) {
        if (command.equals("room.picture")) { Matcher m = Pattern.compile("\"path\"\\s*:\\s*\"([^\"]+)\"").matcher(json); if (!m.find()) return "{\"error\":\"no path\"}"; nativePicture(m.group(1)); return "{\"ok\":true}"; }
        try { return engine.submit(() -> { typed = true; try { return command(command, json); } finally { typed = false; } }).get(); } catch (InterruptedException | ExecutionException e) { return "{\"error\":" + quoted(String.valueOf(e)) + "}"; }
    }
    private String command(String command, String json) {
        String r = Native.call(command, json); Matcher m = Pattern.compile("\"current_plate\":(\\d+)").matcher(r); if (m.find()) plate = Integer.parseInt(m.group(1));
        if (!r.startsWith("{\"ok\"")) say("event failed {\"command\":" + quoted(command) + ",\"answer\":" + quoted(r) + "}");
        return r;
    }

    // ---- called by the frame's thread (pc/ar_pc.cpp)

    /** What a hand did to the scene, as the engine's JSON: 0 tap, 2 moved, 3 took hold of something not selected yet, 4 a frame. */
    private void onRoom(int kind, String json) {
        engine.submit(() -> {
            boolean hit = json.contains("\"hit\":true"); int on = number(json, "plate");
            if (kind == 0 || (kind == 3 && hit)) {
                if (!hit && on >= 0 && on != plate) command("plate.select", "{\"plate\":" + on + "}");
                command("selection.set", "{\"items\":[" + (hit ? "{\"obj\":" + number(json, "obj") + ",\"inst\":-1,\"vol\":-1}" : "") + "]}");
            } else if (kind == 2 && json.startsWith("[")) command("selection.translate", "{\"delta\":" + json + "}");
            else if (kind == 2 && json.contains("\"wipe_tower\":")) command("wipe_tower.move", json.replaceFirst("\"wipe_tower\":", "\"plate\":"));
            else if (kind == 2 && json.contains("\"matrix\":")) command("selection.transform_world", json);
            else if (kind == 4) command("selection.rectangle", json);
        });
    }
    /** The system's menu opened, or the headset was taken off. */
    private void onAway() { engine.submit(() -> command("project.backup_now", "{}")); }

    private void onPicture(String path, int w, int h, byte[] px) {
        BufferedImage i = new BufferedImage(2 * w, h, BufferedImage.TYPE_INT_RGB);
        for (int eye = 0; eye < 2; ++eye) for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            int k = 4 * (w * (h * eye + h - 1 - y) + x); i.setRGB(eye * w + x, y, (px[k] & 255) << 16 | (px[k + 1] & 255) << 8 | px[k + 2] & 255);
        }
        try { ImageIO.write(i, "png", new File(path)); say("event picture {\"path\":" + quoted(path) + "}"); } catch (IOException e) { say("event picture {\"error\":" + quoted(String.valueOf(e)) + "}"); }
    }

    private static int number(String json, String key) { Matcher m = Pattern.compile("\"" + key + "\":(-?\\d+)").matcher(json); return m.find() ? Integer.parseInt(m.group(1)) : -1; }
    private static String quoted(String s) { return '"' + s.replace("\\", "\\\\").replace("\"", "\\\"").replace("\n", "\\n") + '"'; }
}
