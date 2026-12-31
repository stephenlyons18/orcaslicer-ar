package org.orcaport.mobile.engine;

import java.io.*;
import java.nio.charset.StandardCharsets;

/**
 * The engine on a PC without a window: each input line is a command and its JSON, each answer one line of JSON. Lines that start
 * with "event" or "ask" are what the engine tells or asks meanwhile; a question is answered with the next input line.
 *   java ... Console <resources> <data folder>
 */
public final class Console {
    private static PrintStream out;
    private static BufferedReader in;
    private static synchronized void say(String line) { out.println(line); out.flush(); }

    public void onEvent(String kind, String json) { say("event " + kind + " " + json); }
    public String onAsk(String json) {
        say("ask " + json);
        try { String line = in.readLine(); return line == null ? "{}" : line; } catch (IOException e) { return "{}"; }
    }

    public static void main(String[] a) throws IOException {
        // the engine takes the standard output for its own lines: ours goes to a copy made before (tools/pc.sh: 3>&1)
        out = new PrintStream(new FileOutputStream("/dev/fd/3"), false, "UTF-8");
        in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
        say(Native.init(new Console(), a[0], a[1], "en"));
        for (String line; (line = in.readLine()) != null; ) {
            if (line.isBlank()) continue;
            int cut = line.indexOf(' ');
            say(Native.call(cut < 0 ? line : line.substring(0, cut), cut < 0 ? "{}" : line.substring(cut + 1)));
        }
        System.exit(0);           // the engine keeps threads of its own
    }
}
