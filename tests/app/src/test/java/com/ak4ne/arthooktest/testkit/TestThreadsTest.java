package com.ak4ne.arthooktest.testkit;

import org.junit.Test;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.concurrent.atomic.AtomicInteger;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertThrows;
import static org.junit.Assert.assertTrue;

public class TestThreadsTest {
    @Test
    public void childFailureReachesTheParentAfterPeersFinish() {
        AtomicInteger completed = new AtomicInteger();
        IllegalStateException problem = new IllegalStateException("worker failure");
        AssertionError failure = assertThrows(AssertionError.class, () ->
                TestThreads.runTogether("workers", 4, 5000, i -> {
                    if (i == 1) throw problem;
                    completed.incrementAndGet();
                }));
        assertSame(problem, failure.getCause());
        assertEquals(3, completed.get());
    }

    @Test
    public void expiredDeadlineStillWaitsForTheChildToExit() throws Exception {
        CountDownLatch release = new CountDownLatch(1);
        CountDownLatch entered = new CountDownLatch(1);
        Thread child = new Thread(() -> {
            try {
                release.await();
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }, "held-child");
        FutureTask<Void> parent = new FutureTask<>(() -> {
            entered.countDown();
            TestThreads.join(0, child);
            return null;
        });
        child.start();
        try {
            new Thread(parent).start();
            assertTrue(entered.await(5, TimeUnit.SECONDS));
            assertThrows(TimeoutException.class, () -> parent.get(100, TimeUnit.MILLISECONDS));
        } finally {
            release.countDown();
        }
        ExecutionException result = assertThrows(ExecutionException.class,
                () -> parent.get(5, TimeUnit.SECONDS));
        assertTrue(result.getCause() instanceof AssertionError);
        assertTrue(result.getCause().getMessage().contains("held-child"));
    }
}
