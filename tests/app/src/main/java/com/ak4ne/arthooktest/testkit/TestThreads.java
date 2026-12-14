package com.ak4ne.arthooktest.testkit;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import java.util.function.IntConsumer;

/** Keep child threads within the lifetime of their test case. */
public final class TestThreads {
    private TestThreads() {}

    public static void runTogether(String name, int count, long timeoutMs, IntConsumer task)
            throws InterruptedException {
        CountDownLatch start = new CountDownLatch(1);
        AtomicReference<Throwable> failure = new AtomicReference<>();
        Thread[] workers = new Thread[count];
        for (int i = 0; i < count; i++) {
            final int index = i;
            workers[i] = new Thread(() -> {
                try {
                    start.await();
                    task.accept(index);
                } catch (Throwable t) {
                    failure.compareAndSet(null, t);
                }
            }, name + "-" + i);
        }
        try {
            for (Thread worker : workers) worker.start();
        } finally {
            start.countDown();
            join(timeoutMs, workers);
        }
        if (failure.get() != null)
            throw new AssertionError(name + " worker failed: " + failure.get(), failure.get());
    }

    public static void join(long timeoutMs, Thread... workers) throws InterruptedException {
        long deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(timeoutMs);
        try {
            for (Thread worker : workers) {
                TimeUnit.NANOSECONDS.timedJoin(worker, deadline - System.nanoTime());
                if (worker.isAlive())
                    throw new AssertionError(worker.getName() + " still running after " + timeoutMs + "ms");
            }
        } finally {
            // TestRunner enforces the case deadline. If it cancels this test,
            // hold off teardown and subsequent runs until all children exit.
            boolean interrupted = false;
            for (Thread worker : workers) {
                while (worker.isAlive()) {
                    try {
                        worker.join();
                    } catch (InterruptedException e) {
                        interrupted = true;
                    }
                }
            }
            if (interrupted) Thread.currentThread().interrupt();
        }
    }
}
