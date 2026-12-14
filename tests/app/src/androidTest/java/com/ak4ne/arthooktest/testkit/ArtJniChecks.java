package com.ak4ne.arthooktest.testkit;

import android.os.Build;
import android.os.Process;

import java.util.Arrays;
import java.util.concurrent.Callable;

/** Ordinary JNI calls in a library independent of the ArtHook test bridge. */
public final class ArtJniChecks {
    private static final String CAT = "JNI";

    private static native String abi();
    private static native int pointerBits();
    private static native long[] arguments(boolean z, byte b, char c, short s, int i, long j,
                                           float f, double d);
    private static native String copyString(String value);
    private static native Object retainDuring(Callable<Object> create, Runnable action);
    private static native String checkNativeThread();

    private static void requiresLibrary(TestRunner r, String name, TestRunner.TestFn check) {
        r.add(CAT, name, () -> {
            // Keep a single load failure from producing six misleading missing-method errors.
            if ("unknown".equals(TestEnvironment.abi)) Assert.skip("libartbaseline.so did not load");
            check.run();
        });
    }

    public static void register(TestRunner r) {
        r.add(CAT, "runtime_abi", () -> {
            Assert.expectEq("unknown", TestEnvironment.abi, "start the ART suite in a fresh process");
            System.loadLibrary("artbaseline");
            TestEnvironment.abi = abi();
            boolean is64 = Process.is64Bit();
            String[] supported = is64 ? Build.SUPPORTED_64_BIT_ABIS : Build.SUPPORTED_32_BIT_ABIS;
            Assert.expectTrue(Arrays.asList(supported).contains(TestEnvironment.abi),
                    TestEnvironment.describe() + " supported=" + Arrays.toString(supported));
            Assert.expectEq(is64 ? 64 : 32, pointerBits(), "native pointer width");
            Assert.expectTrue(TestEnvironment.PAGE_BYTES > 0, "page size unavailable");
        });

        requiresLibrary(r, "primitive_bits", () -> {
            for (int i = -256; i < 256; i++) {
                boolean z = (i & 1) != 0;
                byte b = (byte) i;
                char c = (char) (0xff00 + i);
                short s = (short) (i * 129);
                int n = 0x80000000 ^ i;
                long j = 0x1234567800000000L + i;
                float f = i == 0 ? -0.0f : i * 0.125f;
                double d = i == 0 ? -0.0 : 4_294_967_296.125 + i;
                long[] actual = arguments(z, b, c, s, n, j, f, d);
                long[] expected = { z ? 1 : 0, b, c, s, n, j, Float.floatToRawIntBits(f),
                        Double.doubleToRawLongBits(d) };
                if (!Arrays.equals(expected, actual)) {
                    throw new AssertionError("input " + i + ": " + Arrays.toString(expected)
                            + " got " + Arrays.toString(actual));
                }
            }
        });

        requiresLibrary(r, "utf16_and_null", () -> {
            Assert.expectNull(copyString(null), "JNI null");
            Assert.expectEq("", copyString(""));
            String value = "a\u0000\u03bb\ud83c\udf0d\ud800z";
            Assert.expectEq(value, copyString(value), "UTF-16 code units");
        });

        requiresLibrary(r, "reference_across_gc_request", () -> {
            // Only the native global reference holds the newly created object during the callback.
            int[] result = (int[]) retainDuring(() -> new int[] { 17, -42 }, System::gc);
            Assert.expectTrue(Arrays.equals(new int[] { 17, -42 }, result), "retained array");
        });

        requiresLibrary(r, "callback_exception", () -> {
            IllegalArgumentException marker = new IllegalArgumentException("callback");
            IllegalArgumentException caught = Assert.expectThrows(IllegalArgumentException.class,
                    () -> retainDuring(Object::new, () -> { throw marker; }));
            Assert.expectTrue(caught == marker, "exception identity changed");
            Assert.expectEq("after", retainDuring(() -> "after", () -> {}));
        });

        requiresLibrary(r, "native_thread_attachment", () ->
                Assert.expectEq("ok", checkNativeThread(), "JNI thread lifecycle"));

        requiresLibrary(r, "concurrent_jni", () -> TestThreads.runTogether("jni", 4, 5000, worker -> {
            for (int i = 0; i < 500; i++) {
                String value = worker + "/" + i;
                Assert.expectEq(value, copyString(value));
            }
        }));
    }
}
