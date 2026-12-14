package com.ak4ne.arthooktest;

import android.app.Instrumentation;
import android.widget.GridLayout;
import android.widget.TextView;

import androidx.lifecycle.Observer;
import androidx.test.core.app.ActivityScenario;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import com.ak4ne.arthooktest.testkit.TestResult;
import com.ak4ne.arthooktest.testkit.TestRunner;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

@RunWith(AndroidJUnit4.class)
public class ManualRunTest {
    private final Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();

    private boolean start(TestRunner runner) {
        AtomicBoolean accepted = new AtomicBoolean();
        instrumentation.runOnMainSync(() ->
                accepted.set(ManualRun.start(runner, runner.entries())));
        return accepted.get();
    }

    private TestRunner.Summary awaitSummary() throws InterruptedException {
        CountDownLatch complete = new CountDownLatch(1);
        Observer<ManualRun> observer = run -> {
            if (run.summary != null) complete.countDown();
        };
        instrumentation.runOnMainSync(() -> ManualRun.state().observeForever(observer));
        try {
            assertTrue("missing summary", complete.await(10, TimeUnit.SECONDS));
            return ManualRun.state().getValue().summary;
        } finally {
            instrumentation.runOnMainSync(() -> ManualRun.state().removeObserver(observer));
        }
    }

    @Test
    public void recreationRestoresProgressAndBlocksOverlappingRuns() throws Exception {
        CountDownLatch waiting = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        TestRunner runner = new TestRunner("arthook-runner-test");
        runner.add("runner", "first", () -> {});
        runner.add("runner", "second", 60_000, () -> {
            waiting.countDown();
            release.await();
        });
        try (ActivityScenario<MainActivity> scenario = ActivityScenario.launch(MainActivity.class)) {
            try {
                assertTrue(start(runner));
                assertTrue(waiting.await(10, TimeUnit.SECONDS));
                scenario.recreate();
                assertFalse(start(new TestRunner()));
                scenario.onActivity(activity -> {
                    assertFalse(activity.findViewById(R.id.btn_run_all).isEnabled());
                    GridLayout categories = activity.findViewById(R.id.cat_buttons);
                    assertFalse(categories.getChildAt(0).isEnabled());
                    TextView log = activity.findViewById(R.id.log);
                    assertTrue(log.getText().toString().contains("[PASS] runner/first"));
                });
            } finally {
                release.countDown();
            }
            assertEquals(2, awaitSummary().pass);
            scenario.onActivity(activity -> {
                assertTrue(activity.findViewById(R.id.btn_run_all).isEnabled());
                TextView log = activity.findViewById(R.id.log);
                String text = log.getText().toString();
                assertTrue(text.contains("[PASS] runner/first"));
                assertEquals(text.indexOf("runner/first"), text.lastIndexOf("runner/first"));
                assertTrue(text.contains("[PASS] runner/second"));
            });
        }
    }

    @Test
    public void timeoutBlocksAnotherRunUntilTheWorkerExits() throws Exception {
        CountDownLatch waiting = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        TestRunner runner = new TestRunner("arthook-runner-test");
        runner.add("runner", "uninterruptible", 1000, () -> {
            waiting.countDown();
            while (release.getCount() != 0) {
                try {
                    release.await();
                } catch (InterruptedException ignored) {
                    // A native call can continue after cancellation.
                }
            }
        });
        try {
            assertTrue(start(runner));
            assertTrue(waiting.await(5, TimeUnit.SECONDS));
            assertEquals(TestResult.Status.TIMEOUT, awaitSummary().results.get(0).status);
            assertFalse(start(new TestRunner()));
        } finally {
            release.countDown();
        }
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(5);
        while (runner.hasActiveWorker() && System.nanoTime() < deadline) Thread.sleep(10);
        assertFalse(runner.hasActiveWorker());
        TestRunner retry = new TestRunner("arthook-runner-test");
        retry.add("runner", "retry", () -> {});
        assertTrue(start(retry));
        assertEquals(1, awaitSummary().pass);
    }
}
