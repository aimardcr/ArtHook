package com.ak4ne.arthooktest;

import androidx.test.ext.junit.runners.AndroidJUnit4;

import com.ak4ne.arthooktest.testkit.TestResult;
import com.ak4ne.arthooktest.testkit.TestRunner;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.concurrent.atomic.AtomicBoolean;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;

@RunWith(AndroidJUnit4.class)
public class TestRunnerTimeoutTest {
    @Test
    public void driverInterruptionStopsFollowingTests() {
        TestRunner runner = new TestRunner("arthook-runner-test");
        AtomicBoolean laterRan = new AtomicBoolean();
        runner.add("runner", "interrupted", 1000, () -> Thread.sleep(100));
        runner.add("runner", "later", () -> laterRan.set(true));

        Thread.currentThread().interrupt();
        try {
            TestRunner.Summary summary = runner.run(runner.entries(), null);
            assertEquals(0, summary.pass);
            assertEquals(1, summary.fail);
            assertEquals(1, summary.skip);
            assertEquals(TestResult.Status.FAIL, summary.results.get(0).status);
            assertEquals("interrupted", summary.results.get(0).reason);
            assertEquals(TestResult.Status.SKIP, summary.results.get(1).status);
            assertEquals("not run after driver interruption in interrupted",
                    summary.results.get(1).reason);
            assertFalse(laterRan.get());
        } finally {
            Thread.interrupted();
        }
    }

    @Test
    public void timeoutDoesNotQueueMoreTestsBehindStuckWorker() {
        TestRunner runner = new TestRunner("arthook-runner-test");
        AtomicBoolean laterRan = new AtomicBoolean();
        runner.add("runner", "ignores_interrupt", 10, () -> {
            long deadline = System.nanoTime() + 100_000_000L;
            while (System.nanoTime() < deadline) {
                try {
                    Thread.sleep(5);
                } catch (InterruptedException ignored) {
                    // Model a task that cannot stop promptly after cancellation.
                }
            }
        });
        runner.add("runner", "later", () -> laterRan.set(true));

        TestRunner.Summary summary = runner.run(runner.entries(), null);
        assertEquals(0, summary.pass);
        assertEquals(1, summary.fail);
        assertEquals(1, summary.skip);
        assertEquals(TestResult.Status.TIMEOUT, summary.results.get(0).status);
        assertEquals(TestResult.Status.SKIP, summary.results.get(1).status);
        assertFalse(laterRan.get());
    }
}
