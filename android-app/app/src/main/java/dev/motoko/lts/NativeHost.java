package dev.motoko.lts;

/** JNI edge: native mk_host_call() -> HostApi.nativeDispatch(). */
public final class NativeHost {
    static {
        System.loadLibrary("motoko_host");
    }

    private NativeHost() {}

    /** Register the JNI provider. Called once by HostApi. */
    public static native boolean install();

    /** Test the whole C -> JNI -> Java -> C round-trip. */
    public static native String probe(int op, String request);
}
