package com.ak4ne.arthooktest.testkit;

import android.util.Log;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.function.Consumer;

public final class TestRunner {
    public static final String TAG = "arthook-test";

    public interface TestFn { void run() throws Throwable; }

    public static final class Entry {
        public final String  category;
        public final String  name;
        public final TestFn  fn;
        public final long    timeoutMs;
        public Entry(String c, String n, TestFn f, long t) {
            category = c; name = n; fn = f; timeoutMs = t;
        }
    }

    public static final class Summary {
        public final List<TestResult> results = new ArrayList<>();
        public int pass, fail, skip;

        public int total() { return pass + fail + skip; }

        public void add(TestResult r) {
            results.add(r);
            switch (r.status) {
                case PASS: pass++; break;
                case FAIL:
                case TIMEOUT: fail++; break;
                case SKIP: skip++; break;
            }
        }
    }

    public interface ProgressListener { void onProgress(TestResult r, int idx, int total); }

    private final List<Entry> tests = new ArrayList<>();
    private final String logTag;
    private volatile ExecutorService lastWorker;

    public TestRunner() { this(TAG); }

    public TestRunner(String logTag) { this.logTag = logTag; }

    public void add(String category, String name, TestFn fn) {
        tests.add(new Entry(category, name, fn, 10_000));
    }

    public void add(String category, String name, long timeoutMs, TestFn fn) {
        tests.add(new Entry(category, name, fn, timeoutMs));
    }

    public List<Entry> entries() { return tests; }

    /** A cancelled native call can outlive the summary returned by run(). */
    public boolean hasActiveWorker() {
        ExecutorService worker = lastWorker;
        return worker != null && !worker.isTerminated();
    }

    /** Called by the manual driver after run() returns, never by the UI thread. */
    public void awaitWorkerExit() {
        ExecutorService worker = lastWorker;
        if (worker == null) return;
        boolean interrupted = false;
        while (!worker.isTerminated()) {
            try {
                worker.awaitTermination(Long.MAX_VALUE, TimeUnit.NANOSECONDS);
            } catch (InterruptedException e) {
                interrupted = true;
            }
        }
        if (interrupted) Thread.currentThread().interrupt();
    }

    public List<Entry> byCategory(String c) {
        List<Entry> out = new ArrayList<>();
        for (Entry e : tests) if (e.category.equals(c)) out.add(e);
        return out;
    }

    public Summary run(List<Entry> subset, ProgressListener listener) {
        return run(subset, listener, null);
    }

    public Summary run(List<Entry> subset, ProgressListener listener, Consumer<String> onStart) {
        Summary s = new Summary();
        ExecutorService exec = Executors.newSingleThreadExecutor(r -> {
            Thread t = new Thread(r, "arthook-test");
            t.setDaemon(true);
            return t;
        });
        lastWorker = exec;
        try {
            for (int i = 0; i < subset.size(); i++) {
                Entry e = subset.get(i);
                Log.i(logTag, "RUN test=" + e.name);
                if (onStart != null) onStart.accept(e.name);
                TestResult r = runOne(exec, e);
                s.add(r);
                if (listener != null) listener.onProgress(r, i, subset.size());
                if (r.status == TestResult.Status.TIMEOUT || Thread.currentThread().isInterrupted()) {
                    // A timed-out native call may keep the worker occupied.
                    // An interrupted driver cannot wait for later results.
                    String reason = r.status == TestResult.Status.TIMEOUT
                            ? "not run after timeout in " + e.name
                            : "not run after driver interruption in " + e.name;
                    for (int j = i + 1; j < subset.size(); j++) {
                        Entry remaining = subset.get(j);
                        TestResult skipped = new TestResult(
                                remaining.category, remaining.name,
                                TestResult.Status.SKIP, reason, 0);
                        s.add(skipped);
                        if (listener != null)
                            listener.onProgress(skipped, j, subset.size());
                    }
                    break;
                }
            }
        } finally {
            exec.shutdownNow();
        }
        logSummary(s);
        return s;
    }

    private TestResult runOne(ExecutorService exec, Entry e) {
        long t0 = System.nanoTime();
        Future<?> f = exec.submit(() -> {
            try { e.fn.run(); }
            catch (Throwable t) { throw new RuntimeException(t); }
        });
        try {
            f.get(e.timeoutMs, TimeUnit.MILLISECONDS);
            long ms = (System.nanoTime() - t0) / 1_000_000L;
            return new TestResult(e.category, e.name, TestResult.Status.PASS, null, ms);
        } catch (TimeoutException te) {
            f.cancel(true);
            long ms = (System.nanoTime() - t0) / 1_000_000L;
            return new TestResult(e.category, e.name, TestResult.Status.TIMEOUT,
                                  "timeout after " + e.timeoutMs + "ms", ms);
        } catch (ExecutionException ee) {
            long ms = (System.nanoTime() - t0) / 1_000_000L;
            Throwable cause = ee.getCause();
            if (cause instanceof RuntimeException && cause.getCause() != null)
                cause = cause.getCause();
            if (cause instanceof SkipException)
                return new TestResult(e.category, e.name, TestResult.Status.SKIP, cause.getMessage(), ms);
            return new TestResult(e.category, e.name, TestResult.Status.FAIL,
                                  cause == null ? "ExecutionException" : describe(cause), ms);
        } catch (InterruptedException ie) {
            f.cancel(true);
            Thread.currentThread().interrupt();
            long ms = (System.nanoTime() - t0) / 1_000_000L;
            return new TestResult(e.category, e.name, TestResult.Status.FAIL, "interrupted", ms);
        }
    }

    private static String describe(Throwable t) {
        StringBuilder sb = new StringBuilder(t.getClass().getSimpleName());
        if (t.getMessage() != null) sb.append(": ").append(t.getMessage());
        StackTraceElement[] st = t.getStackTrace();
        if (st.length > 0) sb.append(" @ ").append(st[0]);
        return sb.toString();
    }

    private void logSummary(Summary s) {
        Log.i(logTag, String.format(Locale.ROOT, "SUMMARY pass=%d fail=%d skip=%d total=%d",
                s.pass, s.fail, s.skip, s.total()));
        for (TestResult r : s.results) {
            if (r.status == TestResult.Status.FAIL || r.status == TestResult.Status.TIMEOUT)
                Log.i(logTag, String.format("%s test=%s reason=\"%s\"",
                                         r.status, r.name,
                                         r.reason == null ? "" : r.reason));
            else if (r.status == TestResult.Status.SKIP)
                Log.i(logTag, String.format("SKIP test=%s reason=\"%s\"",
                                         r.name, r.reason == null ? "" : r.reason));
        }
    }
}
