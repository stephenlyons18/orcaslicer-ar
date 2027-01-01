package org.orcaport.mobile.engine;

/** The engine's entry points a console needs; the app's own list is Native.kt in the engine. */
public final class Native {
    static { System.loadLibrary("orcacore"); }
    public static void load() {}
    public static native String init(Object host, String resources, String data, String language);
    public static native String call(String command, String args);
    public static native String pure(String command, String args);
}
