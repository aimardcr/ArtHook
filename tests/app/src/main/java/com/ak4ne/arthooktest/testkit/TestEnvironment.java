package com.ak4ne.arthooktest.testkit;

import android.os.Process;
import android.system.Os;
import android.system.OsConstants;

public final class TestEnvironment {
    private TestEnvironment() {}

    // The driver must still be able to report a timeout during native initialization.
    static volatile String abi = "unknown";
    public static final long PAGE_BYTES = Os.sysconf(OsConstants._SC_PAGESIZE);

    public static String describe() {
        return "abi=" + abi + " bits=" + (Process.is64Bit() ? 64 : 32)
                + " pageBytes=" + PAGE_BYTES;
    }
}
