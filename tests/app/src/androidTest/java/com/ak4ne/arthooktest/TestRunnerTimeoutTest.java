package com.ak4ne.arthooktest;

import androidx.test.ext.junit.runners.AndroidJUnit4;

import com.ak4ne.arthooktest.testkit.TestResult;
import com.ak4ne.arthooktest.testkit.TestRunner;
import com.ak4ne.arthooktest.testkit.TestThreads;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

@RunWith(AndroidJUnit4.class)
public class TestRunnerTimeoutTest {
    @Test
    public void cancellationDefersCleanupUntilTheChildExits() throws Exception {
        TestRunner runner = new TestRunner("arthook-runner-test");
        CountDownLatch started = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        CountDownLatch cleaned = new CountDownLatch(1);
        runner.add("runner", "blocked_child", 1000, () -> {
            try {
                TestThreads.runTogether("child", 1, 5000, i -> {
                    started.countDown();
                    try {
                        release.await();
                    } catch (InterruptedException e) {
                        Thread.currentThread().interrupt();
                    }
                });
            } finally {
                cleaned.countDown();
            }
        });
        try {
            TestRunner.Summary summary = runner.run(runner.entries(), null);
            assertEquals(TestResult.Status.TIMEOUT, summary.results.get(0).status);
            assertTrue(started.await(5, TimeUnit.SECONDS));
            assertFalse(cleaned.await(100, TimeUnit.MILLISECONDS));
            assertTrue(runner.hasActiveWorker());
        } finally {
            release.countDown();
        }
        assertTrue(cleaned.await(5, TimeUnit.SECONDS));
    }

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

        List<String> starts = new ArrayList<>();
        TestRunner.Summary summary = runner.run(runner.entries(), null, starts::add);
        assertEquals(Collections.singletonList("ignores_interrupt"), starts);
        assertEquals(0, summary.pass);
        assertEquals(1, summary.fail);
        assertEquals(1, summary.skip);
        assertEquals(TestResult.Status.TIMEOUT, summary.results.get(0).status);
        assertEquals(TestResult.Status.SKIP, summary.results.get(1).status);
        assertFalse(laterRan.get());
    }
}
