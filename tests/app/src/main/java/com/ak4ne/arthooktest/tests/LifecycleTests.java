package com.ak4ne.arthooktest.tests;

import com.ak4ne.arthooktest.Targets;
import com.ak4ne.arthooktest.testkit.Assert;
import com.ak4ne.arthooktest.testkit.NativeBridge;
import com.ak4ne.arthooktest.testkit.TestRunner;

public final class LifecycleTests {
    public static final String CAT = "Lifecycle";

    private static final class WarmedCaller {
        final Targets target = new Targets();

        int invoke(int value) {
            return target.argInt(value);
        }
    }

    public static void register(TestRunner r) {
        r.add(CAT, "hook_uncalled_method", () -> {
            // We hook a method we haven't called this session. We can't
            // truly guarantee "uncalled" across reruns, but we can at least
            // assert the hook fires on the next call.
            Targets t = new Targets();
            NativeBridge.installOrSkip("call_private_m");
            try {
                int v = t.callPrivateM();
                Assert.expectEq(Targets.SENTINEL_INT, v, "hook fires");
            } finally {
                NativeBridge.uninstallHook("call_private_m");
            }
            Assert.expectEq(2, t.callPrivateM(), "original restored");
        });

        r.add(CAT, "hook_after_jit_warmup", 20_000, () -> {
            WarmedCaller caller = new WarmedCaller();
            // Warm the same caller that will be checked after installation.
            int acc = 0;
            for (int i = 0; i < 50_000; i++) acc += caller.invoke(i);
            // Use acc to prevent dead-code elimination.
            Assert.expectTrue(acc != Integer.MIN_VALUE, "guard");
            NativeBridge.installOrSkip("instance_int_arg");
            try {
                int direct = caller.invoke(7);
                int reflected = (Integer) Targets.class.getMethod("argInt", int.class)
                        .invoke(caller.target, 7);
                Assert.expectEq(Targets.SENTINEL_INT, reflected,
                                "reflective dispatch after JIT warmup");
                Assert.expectEq(Targets.SENTINEL_INT, direct,
                                "direct dispatch after JIT warmup (reflection returned "
                                + reflected + ")");
            } finally {
                NativeBridge.uninstallHook("instance_int_arg");
            }
        });

        r.add(CAT, "warmup_caller_after_hook", 20_000, () -> {
            Targets t = new Targets();
            NativeBridge.installOrSkip("instance_int_arg");
            try {
                NativeBridge.resetState("instance_int_arg");
                // Try to JIT-compile a caller while the hook is installed.
                int acc = 0;
                for (int i = 0; i < 50_000; i++) {
                    int r2 = t.argInt(i);
                    acc += r2;
                    Assert.expectEq(Targets.SENTINEL_INT, r2,
                                    "hook missed at iter " + i
                                    + "; caller may have inlined original");
                }
                Assert.expectTrue(acc != Integer.MIN_VALUE, "guard");
                Assert.expectEq(50_000, NativeBridge.fireCount("instance_int_arg"));
            } finally {
                NativeBridge.uninstallHook("instance_int_arg");
            }
        });
    }
}
