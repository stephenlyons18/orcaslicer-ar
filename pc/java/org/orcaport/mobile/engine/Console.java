package org.orcaport.mobile.engine;

import java.io.*;
import java.nio.charset.StandardCharsets;

/**
 * The engine on a PC without a window: each input line is a command and its JSON, each answer one line of JSON. Lines that start
 * with "event" or "ask" are what the engine tells or asks meanwhile; a question is answered with the next input line.
 *   java ... Console <resources> <data folder>
 */
public class Console {
    private static PrintStream out;
    private static BufferedReader in;
    private static native void quit(int code);
    protected static synchronized void say(String line) { out.println(line); out.flush(); }

    public void onEvent(String kind, String json) { say("event " + kind + " " + json); }
    public String onAsk(String json) {
        say("ask " + json);
        try { String line = in.readLine(); return line == null ? "{}" : line; } catch (IOException e) { return "{}"; }
    }

    /** One command, as an input line has it. */
    protected String run(String command, String json) { return Native.call(command, json); }

    public static void main(String[] a) throws IOException { new Console().talk(a[0], a[1]); }

    protected void talk(String resources, String data) throws IOException {
        // the engine takes the standard output for its own lines: ours goes to a copy made before (tools/pc.sh: 3>&1)
        out = new PrintStream(new FileOutputStream("/dev/fd/3"), false, "UTF-8");
        in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
        say(Native.init(this, resources, data, "en")); ready();
        for (String line; (line = in.readLine()) != null; ) {
            if (line.isBlank()) continue;
            int cut = line.indexOf(' ');
            say(run(cut < 0 ? line : line.substring(0, cut), cut < 0 ? "{}" : line.substring(cut + 1)));
        }
        end();
    }
    protected void ready() {}
    protected static void end() { quit(0); }
}
