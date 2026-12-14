package com.ak4ne.arthooktest.testkit;

// Native test bridge. Tests are identified by short string keys mapped on
// the native side to a target {class, name, signature} and replacement.
// installHook / uninstallHook return arthook::Status as int (0 = kOk).
public final class NativeBridge {
    static {
        System.loadLibrary("arthooktest");
        TestEnvironment.abi = nativeAbi();
    }
    private NativeBridge() {}

    public static native int    installHook(String testKey);
    public static native int    installHookOnReflected(String testKey, java.lang.reflect.Method m);
    public static native int    installDefaultDirect();
    public static native int    uninstallDefaultDirect();
    public static native int    uninstallHook(String testKey);
    public static native boolean toggleIntPassthrough(boolean passthrough);
    public static native int    replaceDefaultHook();
    public static native void   resetState(String testKey);
    public static native boolean targetIsNative(String testKey);

    // arthook::Status::kNoJniBridge ordinal (see ArtHook.h). installHook
    // returns this for a non-native target when no JNI bridge was captured on
    // this device, so non-native hooks can't work here.
    public static final int STATUS_NO_JNI_BRIDGE = 9;
    public static final int STATUS_ALREADY_HOOKED = 5;
    public static final int STATUS_UNSUPPORTED_TARGET = 15;

    public static native int    fireCount(String testKey);
    public static native long   lastLongArg(String testKey, int idx);
    public static native double lastDoubleArg(String testKey, int idx);
    public static native String lastStringArg(String testKey, int idx);
    public static native int    lastObjectArrayLen(String testKey);
    public static native boolean lastObjectArrayHadNull(String testKey);
    public static native int    lastStringLength(String testKey);

    // Backup invocation (works for both native and non-native targets).
    public static native String invokeBackupStringInst(String testKey, Object thiz, String arg);
    public static native String invokeBackupStringNoArg(String testKey, Object thiz);
    public static native String typedDefaultRoundTrip(Object thiz);
    public static native int    invokeBackupIntInst(String testKey, Object thiz, int arg);
    public static native int    invokeLazyNativeBackup();
    public static native int    installLazyNativeWithoutBackup();
    public static native int    typedBackupRoundTrip(Object thiz, int arg);
    public static native String defaultDispatchPaths(Object thiz);

    // Diagnostics.
    private static native String nativeAbi();
    public static native boolean isInitialized();
    public static native long   processRssKb();
    public static native int    openFdCount();
    public static native int    trampolinePagesInUse();

    // Init path tests.
    public static native int    initializeAgain();
    public static native int    verifyAgain();
    public static native int    preinitHookStatus();

    /**
     * Install a hook, but skip the test if it fails only because the JNI
     * bridge wasn't captured on this device (non-native targets need it).
     */
    public static void installOrSkip(String key) {
        int rc = installHook(key);
        if (rc == STATUS_NO_JNI_BRIDGE)
            throw new SkipException(
                    "JNI bridge unavailable on this device; non-native hooks disabled");
        if (rc != 0)
            throw new AssertionError("installHook(" + key + ") rc: expected 0 got " + rc);
    }
}
