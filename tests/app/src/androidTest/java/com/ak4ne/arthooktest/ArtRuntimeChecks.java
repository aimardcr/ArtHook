package com.ak4ne.arthooktest;

import androidx.test.platform.app.InstrumentationRegistry;

import com.ak4ne.arthooktest.testkit.ArtJniChecks;
import com.ak4ne.arthooktest.testkit.Assert;
import com.ak4ne.arthooktest.testkit.TestRunner;
import com.ak4ne.arthooktest.testkit.TestThreads;

import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.UnaryOperator;

import dalvik.system.PathClassLoader;

/** Unmodified app code. Run once in a fresh instrumentation process. */
final class ArtRuntimeChecks {
    private static final String CAT = "ART";
    private static final AtomicInteger initializations = new AtomicInteger();

    private static class FirstUse {
        static final int value = initializations.incrementAndGet();
    }

    private static class FailedInit {
        static final int value = fail();

        private static int fail() {
            throw new IllegalStateException("fixture initialization");
        }
    }

    static final class Bracket implements UnaryOperator<String> {
        @Override public String apply(String value) { return "[" + value + "]"; }
    }

    static void register(TestRunner r) {
        JavaBaselineTest baseline = new JavaBaselineTest();
        r.add(CAT, "direct_and_reflected", baseline::directAndReflectiveCallsAgreeAfterRepeatedUse);
        r.add(CAT, "mixed_arguments", baseline::mixedArgumentsRetainTheirValues);
        r.add(CAT, "concurrent_inputs", baseline::concurrentCallersSeeTheirOwnInputs);

        r.add(CAT, "class_initializes_once", () -> {
            Class.forName(FirstUse.class.getName(), false, FirstUse.class.getClassLoader());
            Assert.expectEq(0, initializations.get(), "premature class initialization");
            TestThreads.runTogether("first-use", 8, 5000, i -> Assert.expectEq(1, FirstUse.value));
            Assert.expectEq(1, initializations.get(), "class initializer count");
        });

        r.add(CAT, "failed_class_initialization", () -> {
            Class<?> cls = FailedInit.class;
            Assert.ThrowingRunnable init = () -> Class.forName(cls.getName(), true, cls.getClassLoader());
            ExceptionInInitializerError first = Assert.expectThrows(ExceptionInInitializerError.class, init);
            Assert.expectTrue(first.getCause() instanceof IllegalStateException, "initializer cause");
            Assert.expectThrows(NoClassDefFoundError.class, init);
        });

        r.add(CAT, "class_loader_isolation", () -> {
            String apk = InstrumentationRegistry.getInstrumentation()
                    .getTargetContext().getApplicationInfo().sourceDir;
            ClassLoader loader = new PathClassLoader(apk, Object.class.getClassLoader());
            Class<?> copy = Class.forName(Targets.class.getName(), true, loader);
            Assert.expectTrue(copy.getClassLoader() == loader, "unexpected parent delegation");
            Assert.expectFalse(Targets.class.isAssignableFrom(copy), "shared class identity");
            int before = Targets.staticCallCount.get();
            AtomicInteger count = (AtomicInteger) copy.getField("staticCallCount").get(null);
            Assert.expectEq(0, count.get());
            copy.getMethod("staticDoNothing").invoke(null);
            Assert.expectEq(1, count.get());
            Assert.expectEq(before, Targets.staticCallCount.get(), "shared static state");
        });

        r.add(CAT, "constructor_and_private_method", () -> {
            Targets.CtorTarget obj = Targets.CtorTarget.class.getConstructor(int.class).newInstance(70);
            Assert.expectEq(71, obj.initVal);
            Targets target = new Targets();
            Method method = Targets.class.getDeclaredMethod("privateM");
            Assert.expectTrue(Modifier.isPrivate(method.getModifiers()), "expected a private method");
            method.setAccessible(true);
            Assert.expectEq(2, (int) method.invoke(target));
            Assert.expectEq(2, target.callPrivateM());
        });

        r.add(CAT, "virtual_method_handle", () -> {
            MethodHandle describe = MethodHandles.lookup().findVirtual(
                    Targets.Parent.class, "describe", MethodType.methodType(String.class));
            Targets.Parent[] receivers = { new Targets.Parent(), new Targets.Child() };
            for (int i = 0; i < 20_000; i++) {
                Targets.Parent receiver = receivers[i & 1];
                String expected = (i & 1) == 0 ? "Parent" : "Child";
                Assert.expectEq(expected, receiver.describe());
                Assert.expectEq(expected, (String) describe.invokeExact(receiver));
            }
        });

        r.add(CAT, "interface_defaults", () -> {
            Method method = Targets.DefaultGreeter.class.getMethod("defaultGreet");
            Targets.DefaultGreeter[] receivers = { new Targets.UsesDefault(), new Targets.DefaultChild() };
            for (Targets.DefaultGreeter receiver : receivers) {
                Assert.expectEq("default-greet", receiver.defaultGreet());
                Assert.expectEq("default-greet", method.invoke(receiver));
            }
            Targets.UsesMultipleDefaults pair = new Targets.UsesMultipleDefaults();
            Assert.expectEq("first-default", ((Targets.FirstDefault) pair).firstDefault());
            Assert.expectEq("second-default", ((Targets.SecondDefault) pair).secondDefault());
            Assert.expectEq("own4", pair.ownMethod());
        });

        r.add(CAT, "generic_bridge", () -> {
            UnaryOperator<String> target = new Bracket();
            Method bridge = Bracket.class.getDeclaredMethod("apply", Object.class);
            Assert.expectTrue(bridge.isBridge(), "missing bridge for erased method");
            Assert.expectEq("[typed]", target.apply("typed"));
            Assert.expectEq("[erased]", bridge.invoke(target, "erased"));
            InvocationTargetException error = Assert.expectThrows(
                    InvocationTargetException.class, () -> bridge.invoke(target, 42));
            Assert.expectTrue(error.getCause() instanceof ClassCastException, "bridge input check");
        });

        r.add(CAT, "array_copy", () -> {
            int[] data = { 1, 2, 3, 4 };
            System.arraycopy(data, 0, data, 1, 3);
            Assert.expectTrue(Arrays.equals(new int[] { 1, 1, 2, 3 }, data), "overlapping copy");
            Object[] source = { "first", 7, "last" };
            String[] dest = { "a", "b", "c" };
            Assert.expectThrows(ArrayStoreException.class,
                    () -> System.arraycopy(source, 0, dest, 0, source.length));
            Assert.expectTrue(Arrays.equals(new String[] { "first", "b", "c" }, dest),
                    "copy must stop at the first incompatible element");
        });

        r.add(CAT, "exception_propagation", () -> {
            Targets target = new Targets();
            RuntimeException direct = Assert.expectThrows(RuntimeException.class, target::throwsRuntime);
            Method method = Targets.class.getMethod("throwsRuntime");
            InvocationTargetException reflected = Assert.expectThrows(
                    InvocationTargetException.class, () -> method.invoke(target));
            Assert.expectEq("orig", direct.getMessage());
            Assert.expectEq(direct.getClass(), reflected.getCause().getClass());
            Assert.expectEq("orig", reflected.getCause().getMessage());
            Assert.expectEq(42, target.finalReturn42());
        });

        r.add(CAT, "monitor_contention", () -> {
            Targets target = new Targets();
            TestThreads.runTogether("monitor", 4, 5000, worker -> {
                for (int i = 0; i < 5000; i++) target.syncIncrement();
            });
            Assert.expectEq(20_001, target.syncIncrement());
        });

        ArtJniChecks.register(r);
    }
}
