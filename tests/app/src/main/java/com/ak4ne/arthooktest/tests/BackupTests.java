package com.ak4ne.arthooktest.tests;

import com.ak4ne.arthooktest.Targets;
import com.ak4ne.arthooktest.testkit.Assert;
import com.ak4ne.arthooktest.testkit.NativeBridge;
import com.ak4ne.arthooktest.testkit.TestRunner;
import com.ak4ne.arthooktest.testkit.TestThreads;

import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

public final class BackupTests {
    public static final String CAT = "Backup";

    public static void register(TestRunner r) {
        r.add(CAT, "backup_returns_original_value", () -> {
            // Hook that records but does NOT call backup; we invoke backup
            // separately via the native bridge.
            Targets t = new Targets();
            NativeBridge.installOrSkip("instance_string_concat");
            try {
                String invoked = NativeBridge.invokeBackupStringInst(
                        "instance_string_concat", t, "bar");
                Assert.expectEq("[bar]", invoked, "backup returns original");
            } finally {
                NativeBridge.uninstallHook("instance_string_concat");
            }
        });

        r.add(CAT, "backup_call_from_hook_wrap", () -> {
            // The hook calls backup internally and wraps the result.
            Targets t = new Targets();
            NativeBridge.installOrSkip("wrap_concat_with_backup");
            try {
                String r2 = t.concat("baz");
                Assert.expectEq("WRAP([baz])", r2, "wrap-pattern");
            } finally {
                NativeBridge.uninstallHook("wrap_concat_with_backup");
            }
            Assert.expectEq("[baz]", t.concat("baz"), "post");
        });

        r.add(CAT, "backup_call_from_different_thread", () -> {
            Targets t = new Targets();
            NativeBridge.installOrSkip("instance_string_concat");
            try {
                final String[] out = new String[1];
                TestThreads.runTogether("backup", 1, 5000, i -> {
                    out[0] = NativeBridge.invokeBackupStringInst(
                            "instance_string_concat", t, "thr");
                });
                Assert.expectEq("[thr]", out[0], "backup callable from another thread");
            } finally {
                NativeBridge.uninstallHook("instance_string_concat");
            }
        });

        r.add(CAT, "backup_loop_1000x", () -> {
            Targets t = new Targets();
            NativeBridge.installOrSkip("instance_string_concat");
            try {
                for (int i = 0; i < 1000; i++) {
                    if (i % 100 == 0) System.gc();
                    String r2 = NativeBridge.invokeBackupStringInst(
                            "instance_string_concat", t, "x" + i);
                    if (!("[x" + i + "]").equals(r2))
                        throw new AssertionError("drift at iter " + i + ": got " + r2);
                }
            } finally {
                NativeBridge.uninstallHook("instance_string_concat");
            }
        });
    }

    public static void registerGcStress(TestRunner r) {
        r.add(CAT, "backup_during_concurrent_gc", 60_000, () -> {
            Targets target = new Targets();
            NativeBridge.installOrSkip("instance_string_concat");
            AtomicBoolean running = new AtomicBoolean(true);
            AtomicInteger gcCount = new AtomicInteger();
            Thread collector = new Thread(() -> {
                byte[][] pressure = new byte[8][];
                int index = 0;
                while (running.get()) {
                    pressure[index++ & 7] = new byte[256 * 1024];
                    System.gc();
                    gcCount.incrementAndGet();
                }
            }, "backup-gc");
            collector.start();
            try {
                int i = 0;
                long deadline = System.nanoTime() + 45_000_000_000L;
                while ((i < 20_000 || gcCount.get() < 20) && System.nanoTime() < deadline) {
                    String value = NativeBridge.invokeBackupStringInst(
                            "instance_string_concat", target, "x");
                    Assert.expectEq("[x]", value, "backup under GC at " + i);
                    i++;
                }
                Assert.expectTrue(i >= 20_000, "too few backup calls: " + i);
                Assert.expectTrue(gcCount.get() >= 20, "too few GCs: " + gcCount.get());
            } finally {
                running.set(false);
                collector.join(5000);
                Assert.expectFalse(collector.isAlive(), "GC thread stuck");
                NativeBridge.uninstallHook("instance_string_concat");
            }
        });
    }

    public static void registerInstallGcStress(TestRunner r) {
        r.add(CAT, "install_during_concurrent_gc", 60_000, () -> {
            Targets target = new Targets();
            AtomicBoolean running = new AtomicBoolean(true);
            AtomicInteger gcCount = new AtomicInteger();
            Thread collector = new Thread(() -> {
                byte[][] pressure = new byte[8][];
                int index = 0;
                while (running.get()) {
                    pressure[index++ & 7] = new byte[256 * 1024];
                    System.gc();
                    gcCount.incrementAndGet();
                }
            }, "install-gc");
            collector.start();
            try {
                int i = 0;
                long deadline = System.nanoTime() + 45_000_000_000L;
                while ((i < 30 || gcCount.get() < 20) && System.nanoTime() < deadline) {
                    NativeBridge.installOrSkip("instance_int_arg");
                    try {
                        Assert.expectEq(Targets.SENTINEL_INT, target.argInt(i), "hooked at " + i);
                    } finally {
                        Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
                    }
                    Assert.expectEq(i + 1, target.argInt(i), "restored at " + i);
                    i++;
                }
                Assert.expectTrue(i >= 10, "too few transitions: " + i);
                Assert.expectTrue(gcCount.get() >= 20, "too few GCs: " + gcCount.get());
            } finally {
                running.set(false);
                collector.join(5000);
                Assert.expectFalse(collector.isAlive(), "GC thread stuck");
            }
        });
    }

    public static void registerPostUnhookGcStress(TestRunner r) {
        r.add(CAT, "backup_after_unhook_gc", 60_000, () -> {
            Targets target = new Targets();
            NativeBridge.installOrSkip("instance_string_concat");
            Assert.expectEq(0, NativeBridge.uninstallHook("instance_string_concat"));
            AtomicBoolean running = new AtomicBoolean(true);
            AtomicInteger gcCount = new AtomicInteger();
            Thread collector = new Thread(() -> {
                byte[][] pressure = new byte[8][];
                int index = 0;
                while (running.get()) {
                    pressure[index++ & 7] = new byte[256 * 1024];
                    System.gc();
                    gcCount.incrementAndGet();
                }
            }, "post-unhook-gc");
            collector.start();
            try {
                int i = 0;
                long deadline = System.nanoTime() + 45_000_000_000L;
                while ((i < 10_000 || gcCount.get() < 20) && System.nanoTime() < deadline) {
                    String value = NativeBridge.invokeBackupStringInst(
                            "instance_string_concat", target, "x");
                    Assert.expectEq("[x]", value, "post-unhook backup at " + i);
                    i++;
                }
                Assert.expectTrue(i >= 10_000, "too few backup calls: " + i);
                Assert.expectTrue(gcCount.get() >= 20, "too few GCs: " + gcCount.get());
            } finally {
                running.set(false);
                collector.join(5000);
                Assert.expectFalse(collector.isAlive(), "GC thread stuck");
            }
        });
    }

    public static void registerTypedGcStress(TestRunner r) {
        r.add(CAT, "typed_backup_during_gc", 60_000, () -> {
            Targets target = new Targets();
            AtomicBoolean running = new AtomicBoolean(true);
            AtomicInteger gcCount = new AtomicInteger();
            Thread collector = new Thread(() -> {
                byte[][] pressure = new byte[8][];
                int index = 0;
                while (running.get()) {
                    pressure[index++ & 7] = new byte[256 * 1024];
                    System.gc();
                    gcCount.incrementAndGet();
                }
            }, "typed-backup-gc");
            collector.start();
            try {
                int i = 0;
                long deadline = System.nanoTime() + 45_000_000_000L;
                while ((i < 30 || gcCount.get() < 20) && System.nanoTime() < deadline) {
                    Assert.expectEq(i + 1, NativeBridge.typedBackupRoundTrip(target, i),
                            "typed backup at " + i);
                    i++;
                }
                Assert.expectTrue(i >= 10, "too few typed calls: " + i);
                Assert.expectTrue(gcCount.get() >= 20, "too few GCs: " + gcCount.get());
            } finally {
                running.set(false);
                collector.join(5000);
                Assert.expectFalse(collector.isAlive(), "GC thread stuck");
            }
        });
    }
}
