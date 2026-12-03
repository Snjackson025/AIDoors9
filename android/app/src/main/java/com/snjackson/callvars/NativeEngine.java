package com.snjackson.callvars;

/** The Call_Vars equation engine (C++), shared with the Windows program. */
final class NativeEngine {
    static {
        System.loadLibrary("callvars");
    }

    private NativeEngine() {}

    /** Answer for "solve perimeter a=3 b=4", or "" when the text isn't a solve command. */
    static native String solve(String text);
}
