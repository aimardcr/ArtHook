package com.ak4ne.arthooktest.tests;

import com.ak4ne.arthooktest.Targets;
import com.ak4ne.arthooktest.testkit.Assert;
import com.ak4ne.arthooktest.testkit.NativeBridge;
import com.ak4ne.arthooktest.testkit.TestRunner;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

public final class ConcurrencyTests {
    public static final String CAT = "Concurrency";

    public static void register(TestRunner r) {
        r.add(CAT, "double_hook_returns_already_hooked", () -> {
            NativeBridge.installOrSkip("instance_int_arg");
            try {
                int rc2 = NativeBridge.installHook("instance_int_arg");
                Assert.expectTrue(rc2 != 0, "second install should not return kOk");
            } finally {
                NativeBridge.uninstallHook("instance_int_arg");
            }
        });

        r.add(CAT, "concurrent_same_default_install", 30_000, () -> {
            int probe = NativeBridge.installDefaultDirect();
            if (probe == NativeBridge.STATUS_NO_JNI_BRIDGE)
                Assert.skip("JNI bridge unavailable for default method");
            Assert.expectEq(0, probe, "probe install");
            Assert.expectEq(0, NativeBridge.uninstallDefaultDirect(), "probe unhook");

            final int threads = 8;
            for (int round = 0; round < 10; ++round) {
                CountDownLatch start = new CountDownLatch(1);
                CountDownLatch done = new CountDownLatch(threads);
                AtomicInteger installed = new AtomicInteger();
                AtomicInteger already = new AtomicInteger();
                AtomicInteger other = new AtomicInteger();
                for (int i = 0; i < threads; ++i) {
                    new Thread(() -> {
                        try {
                            start.await();
                            int status = NativeBridge.installDefaultDirect();
                            if (status == 0) installed.incrementAndGet();
                            else if (status == NativeBridge.STATUS_ALREADY_HOOKED)
                                already.incrementAndGet();
                            else other.incrementAndGet();
                        } catch (InterruptedException error) {
                            other.incrementAndGet();
                            Thread.currentThread().interrupt();
                        } finally {
                            done.countDown();
                        }
                    }, "default-install-" + i).start();
                }
                start.countDown();
                if (!done.await(25, TimeUnit.SECONDS))
                    throw new AssertionError("same-target installers stuck");
                try {
                    Assert.expectEq(1, installed.get(), "single install round " + round);
                    Assert.expectEq(threads - 1, already.get(),
                            "already hooked round " + round);
                    Assert.expectEq(0, other.get(), "unexpected status round " + round);
                    Assert.expectEq(Targets.SENTINEL_STRING,
                            new Targets.UsesDefault().defaultGreet(), "hooked round " + round);
                } finally {
                    Assert.expectEq(0, NativeBridge.uninstallDefaultDirect(),
                            "unhook round " + round);
                }
                Assert.expectEq("default-greet", new Targets.UsesDefault().defaultGreet(),
                        "restored round " + round);
            }
        });

        r.add(CAT, "lookup_class_init_reenters_from_child", 30_000, () -> {
            NativeBridge.installOrSkip("instance_int_arg");
            try {
                NativeBridge.installOrSkip("reentrant_init");
                try {
                    Assert.expectTrue(Targets.ReentrantInit.childFinishedDuringInit,
                            "class initializer's child was blocked in ArtHook");
                    Assert.expectEq(0, Targets.ReentrantInit.childStatus,
                            "child callback replacement");
                    Assert.expectEq(Targets.SENTINEL_STRING,
                            new Targets.ReentrantInit().value(), "outer hook");
                } finally {
                    Assert.expectEq(0, NativeBridge.uninstallHook("reentrant_init"));
                }
            } finally {
                Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
            }
        });

        r.add(CAT, "unhook_not_hooked", () -> {
            int rc = NativeBridge.uninstallHook("instance_int_arg");
            Assert.expectTrue(rc != 0, "unhooking a method that's not hooked should error");
        });

        r.add(CAT, "hook_unhook_hook_again", () -> {
            Targets t = new Targets();
            for (int i = 0; i < 3; i++) {
                NativeBridge.installOrSkip("instance_int_arg");
                NativeBridge.resetState("instance_int_arg");
                Assert.expectEq(Targets.SENTINEL_INT, t.argInt(10), "iter " + i);
                Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
                Assert.expectEq(11, t.argInt(10), "post iter " + i);
            }
        });

        r.add(CAT, "concurrent_invoke_8x10000", 30_000, () -> {
            Targets t = new Targets();
            NativeBridge.installOrSkip("instance_int_arg");
            NativeBridge.resetState("instance_int_arg");

            final int threads = 8;
            final int iters   = 10_000;
            CountDownLatch start = new CountDownLatch(1);
            CountDownLatch done  = new CountDownLatch(threads);
            AtomicInteger errors = new AtomicInteger();

            List<Thread> ts = new ArrayList<>();
            for (int i = 0; i < threads; i++) {
                Thread th = new Thread(() -> {
                    try { start.await(); } catch (InterruptedException ignored) {}
                    for (int j = 0; j < iters; j++) {
                        int r2 = t.argInt(j);
                        if (r2 != Targets.SENTINEL_INT) errors.incrementAndGet();
                    }
                    done.countDown();
                }, "invoke-thread-" + i);
                ts.add(th);
                th.start();
            }
            start.countDown();
            try {
                if (!done.await(25, TimeUnit.SECONDS))
                    throw new AssertionError("threads did not finish");
                Assert.expectEq(0, errors.get(), "missed-hook count");
                Assert.expectEq(threads * iters, NativeBridge.fireCount("instance_int_arg"),
                                "total hook fires");
            } finally {
                NativeBridge.uninstallHook("instance_int_arg");
            }
        });

        r.add(CAT, "concurrent_install_8_threads", 30_000, () -> {
            final String[] keys = {
                "thread_keys_a", "thread_keys_b", "thread_keys_c", "thread_keys_d",
                "thread_keys_e", "thread_keys_f", "thread_keys_g", "thread_keys_h",
            };
            // Probe once: if these non-native targets need a bridge this device
            // lacks, skip rather than failing inside the threads.
            int probe = NativeBridge.installHook(keys[0]);
            if (probe == NativeBridge.STATUS_NO_JNI_BRIDGE)
                Assert.skip("JNI bridge unavailable; thread_keys_* target non-native methods");
            if (probe == 0) NativeBridge.uninstallHook(keys[0]);
            final int rounds = 50;
            CountDownLatch start = new CountDownLatch(1);
            CountDownLatch done  = new CountDownLatch(keys.length);
            AtomicInteger errors = new AtomicInteger();

            for (String k : keys) {
                Thread th = new Thread(() -> {
                    try { start.await(); } catch (InterruptedException ignored) {}
                    for (int j = 0; j < rounds; j++) {
                        if (NativeBridge.installHook(k) != 0) {
                            errors.incrementAndGet(); break;
                        }
                        if (NativeBridge.uninstallHook(k) != 0) {
                            errors.incrementAndGet(); break;
                        }
                    }
                    done.countDown();
                }, "install-" + k);
                th.start();
            }
            start.countDown();
            if (!done.await(25, TimeUnit.SECONDS))
                throw new AssertionError("install threads stuck");
            Assert.expectEq(0, errors.get(), "install/unhook errors");
        });

        r.add(CAT, "jit_warmup_during_hook_install", 30_000, () -> {
            Targets target = new Targets();
            AtomicBoolean running = new AtomicBoolean(true);
            Thread warmer = new Thread(() -> {
                int value = 0;
                while (running.get()) value = target.argInt(value);
            }, "jit-warmup");
            warmer.start();
            boolean installed = false;
            try {
                Thread.sleep(50);
                NativeBridge.installOrSkip("instance_int_arg");
                installed = true;
                Thread.sleep(50);
            } finally {
                running.set(false);
                warmer.join(5000);
                Assert.expectFalse(warmer.isAlive(), "warmup thread stuck");
                if (installed) {
                    Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"),
                                    "unhook after warmup thread exits");
                }
            }
        });
    }

    public static void registerQuiescentUnhook(TestRunner r) {
        r.add(CAT, "unhook_after_caller_quiesces", 30_000, () -> {
            Targets target = new Targets();
            AtomicBoolean running = new AtomicBoolean(true);
            AtomicInteger mismatches = new AtomicInteger();
            AtomicInteger expected = new AtomicInteger(Targets.SENTINEL_INT);
            Runnable callLoop = () -> {
                while (running.get()) {
                    if (target.argInt(7) != expected.get()) mismatches.incrementAndGet();
                }
            };
            NativeBridge.installOrSkip("instance_int_arg");
            boolean hooked = true;
            try {
                Thread warm = new Thread(callLoop, "caller-before-unhook");
                warm.start();
                try {
                    Thread.sleep(200);
                } finally {
                    running.set(false);
                    warm.join(5000);
                }
                Assert.expectFalse(warm.isAlive(), "warm caller stuck");
                Assert.expectEq(0, mismatches.get(), "hooked caller result");
                int unhookStatus = NativeBridge.uninstallHook("instance_int_arg");
                hooked = unhookStatus != 0;
                Assert.expectEq(0, unhookStatus);

                expected.set(8);
                running.set(true);
                Thread after = new Thread(callLoop, "caller-after-unhook");
                after.start();
                try {
                    Thread.sleep(200);
                } finally {
                    running.set(false);
                    after.join(5000);
                }
                Assert.expectFalse(after.isAlive(), "post-unhook caller stuck");
                Assert.expectEq(0, mismatches.get(), "restored caller result");
            } finally {
                if (hooked) NativeBridge.uninstallHook("instance_int_arg");
            }
        });
    }

    // Explicitly selected by instrumentation only. This reproduces the
    // stale native-dispatch crash on ART builds where unhook restores a Java
    // method while another thread is actively calling it.
    public static void registerActiveUnhookStress(TestRunner r) {
        r.add(CAT, "native_passthrough_during_active_caller", 30_000, () -> {
            Targets target = new Targets();
            AtomicBoolean running = new AtomicBoolean(true);
            AtomicInteger mismatches = new AtomicInteger();
            AtomicInteger callCount = new AtomicInteger();
            NativeBridge.installOrSkip("instance_int_arg");
            Thread caller = new Thread(() -> {
                while (running.get()) {
                    int value = target.argInt(7);
                    callCount.incrementAndGet();
                    if (value != Targets.SENTINEL_INT && value != 8) mismatches.incrementAndGet();
                }
            }, "passthrough-caller");
            caller.start();
            try {
                Thread.sleep(100);
                Assert.expectTrue(callCount.get() > 1000, "caller did not warm up");
                for (int i = 0; i < 1000; i++) {
                    Assert.expectTrue(NativeBridge.toggleIntPassthrough(true), "enable passthrough");
                    Thread.yield();
                    Assert.expectTrue(NativeBridge.toggleIntPassthrough(false), "enable replacement");
                    Thread.yield();
                }
                Assert.expectTrue(NativeBridge.toggleIntPassthrough(true), "final passthrough");
                for (int i = 0; i < 1000; i++) {
                    Assert.expectEq(8, target.argInt(7), "pass-through result");
                }
            } finally {
                running.set(false);
                caller.join(5000);
                Assert.expectFalse(caller.isAlive(), "passthrough caller stuck");
                Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"));
            }
            Assert.expectEq(0, mismatches.get(), "JNI dispatch returned invalid value");
            Assert.expectTrue(callCount.get() > 10000, "insufficient concurrent calls");
        });
        r.add(CAT, "unhook_during_active_caller", 30_000, () -> {
            Targets target = new Targets();
            AtomicBoolean running = new AtomicBoolean(true);
            Thread caller = new Thread(() -> {
                int value = 0;
                while (running.get()) value = target.argInt(value);
            }, "active-caller");
            caller.start();
            try {
                for (int i = 0; i < 100; i++) {
                    NativeBridge.installOrSkip("instance_int_arg");
                    Assert.expectEq(0, NativeBridge.uninstallHook("instance_int_arg"),
                                    "unhook during active caller");
                }
            } finally {
                running.set(false);
                caller.join(5000);
                Assert.expectFalse(caller.isAlive(), "caller thread stuck");
            }
        });
    }
}
