package com.ak4ne.arthooktest.tests;

import com.ak4ne.arthooktest.Targets;
import com.ak4ne.arthooktest.testkit.Assert;
import com.ak4ne.arthooktest.testkit.NativeBridge;
import com.ak4ne.arthooktest.testkit.TestRunner;

public final class ResourceTests {
    public static final String CAT = "Resources";
    public static final String ACTIVE_HOOK_COUNT = "active_hook_count_after_unhook";

    private static int openFdCount() {
        int count = NativeBridge.openFdCount();
        if (count < 0) Assert.skip("Cannot enumerate /proc/self/fd");
        return count;
    }

    private static long rssKb() {
        long rss = NativeBridge.processRssKb();
        if (rss < 0) Assert.skip("Cannot read VmRSS from /proc/self/status");
        return rss;
    }

    public static void register(TestRunner r) {
        r.add(CAT, "fd_count_stable_after_install_unhook_loop", () -> {
            int fdBefore = openFdCount();
            for (int i = 0; i < 25; i++) {
                NativeBridge.installOrSkip("instance_int_arg");
                Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
            }
            int fdAfter = openFdCount();
            // Allow tiny slack, Android may open transient fds for class loading.
            int delta = fdAfter - fdBefore;
            Assert.expectTrue(delta <= 4,
                              "fd leak: before=" + fdBefore + " after=" + fdAfter);
        });

        r.add(CAT, ACTIVE_HOOK_COUNT, () -> {
            int before = NativeBridge.activeTestHookCount();
            NativeBridge.installOrSkip("instance_int_arg");
            try {
                Assert.expectEq(before + 1, NativeBridge.activeTestHookCount(),
                                "expected one additional active hook");
            } finally {
                Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
            }
            Assert.expectEq(before, NativeBridge.activeTestHookCount(),
                            "active hook count should return to baseline");
        });

        r.add(CAT, "rss_growth_bounded_after_loop", 30_000, () -> {
            Targets t = new Targets();
            long rssBefore = rssKb();
            for (int i = 0; i < 10; i++) {
                NativeBridge.installOrSkip("instance_int_arg");
                try {
                    for (int j = 0; j < 1000; j++) t.argInt(j);
                } finally {
                    Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
                }
            }
            long rssAfter = rssKb();
            long deltaKb = rssAfter - rssBefore;
            // Allow for JIT and class loading. Smaller leaks can go undetected.
            Assert.expectTrue(deltaKb < 8 * 1024,
                              "RSS grew by " + deltaKb + " KB (before " + rssBefore
                              + " after " + rssAfter + ")");
        });
    }

    public static void registerHolderGrowth(TestRunner r) {
        r.add(CAT, "backup_holder_growth", 120_000, () -> {
            System.gc();
            // First batch absorbs class loading, JIT, and process warm-up.
            for (int i = 0; i < 400; i++) {
                NativeBridge.installOrSkip("instance_int_arg");
                Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
            }
            System.gc();
            long before = rssKb();
            for (int i = 0; i < 400; i++) {
                NativeBridge.installOrSkip("instance_int_arg");
                Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
            }
            System.gc();
            long after = rssKb();
            android.util.Log.i("arthook-test", "holder-growth before=" + before
                    + " after=" + after + " delta=" + (after - before));
            Assert.expectTrue(after - before < 4 * 1024,
                    "backup holder RSS grew by " + (after - before) + " KB");
        });
    }
}
