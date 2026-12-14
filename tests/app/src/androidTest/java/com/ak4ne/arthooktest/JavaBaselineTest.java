package com.ak4ne.arthooktest;

import androidx.test.ext.junit.runners.AndroidJUnit4;

import com.ak4ne.arthooktest.testkit.Assert;
import com.ak4ne.arthooktest.testkit.TestThreads;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.lang.reflect.Method;

/** Run in a separate instrumentation invocation to exercise the original Java fixtures. */
@RunWith(AndroidJUnit4.class)
public class JavaBaselineTest {
    @Test
    public void directAndReflectiveCallsAgreeAfterRepeatedUse() throws Exception {
        Targets target = new Targets();
        Method method = Targets.class.getMethod("argInt", int.class);
        Assert.expectEq(11, target.argInt(10));
        Assert.expectEq(11, (int) method.invoke(target, 10));
        for (int i = 0; i < 100_000; i++) Assert.expectEq(i + 1, target.argInt(i));
        Assert.expectEq(11, target.argInt(10));
        Assert.expectEq(11, (int) method.invoke(target, 10));
    }

    @Test
    public void mixedArgumentsRetainTheirValues() {
        Targets target = new Targets();
        Assert.expectEq(4_294_967_301L, target.longDoubleInt(4_294_967_296L, 2.5, 3));
        Assert.expectEq(7.25, target.manyDoubles(0.25, -1.0, 3.0, 5.0), 0.0);
        Assert.expectEq(36, target.eightInts(1, 2, 3, 4, 5, 6, 7, 8));
        Assert.expectEq("[sample]", target.concat("sample"));
    }

    @Test
    public void concurrentCallersSeeTheirOwnInputs() throws InterruptedException {
        Targets target = new Targets();
        TestThreads.runTogether("java-baseline", 8, 10_000, worker -> {
            for (int i = 0; i < 10_000; i++) {
                int value = worker * 10_000 + i;
                Assert.expectEq(value + 1, target.argInt(value));
            }
        });
    }
}
