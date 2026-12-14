package com.ak4ne.arthooktest;

import android.app.Instrumentation;
import android.os.Build;
import android.widget.GridLayout;
import android.widget.TextView;

import androidx.lifecycle.Observer;
import androidx.test.core.app.ActivityScenario;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import com.ak4ne.arthooktest.testkit.TestEnvironment;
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

    private static void assertRunControls(MainActivity activity, boolean enabled) {
        assertEquals("Run all", enabled, activity.findViewById(R.id.btn_run_all).isEnabled());
        GridLayout categories = activity.findViewById(R.id.cat_buttons);
        for (int i = 0; i < categories.getChildCount(); i++) {
            assertEquals("category " + i, enabled, categories.getChildAt(i).isEnabled());
        }
        assertTrue(activity.findViewById(R.id.btn_copy).isEnabled());
    }

    private static void assertCopiedResults(MainActivity activity) {
        CharSequence copied = activity.resultsClip().getItemAt(0).getText();
        assertTrue("expected plain text", copied instanceof String);
        String text = copied.toString();
        TextView log = activity.findViewById(R.id.log);
        TextView summary = activity.findViewById(R.id.summary);
        assertTrue(text.contains(Build.MODEL + ", API " + Build.VERSION.SDK_INT));
        assertTrue(text.contains(TestEnvironment.describe()));
        assertTrue(text.contains(summary.getText()));
        assertTrue(text.endsWith(log.getText().toString()));
    }

    private TestRunner.Summary awaitSummary(boolean waitForExit) throws InterruptedException {
        CountDownLatch complete = new CountDownLatch(1);
        Observer<ManualRun> observer = run -> {
            if (run.summary != null && (!waitForExit || run.readyForNextRun)) complete.countDown();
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
                    assertRunControls(activity, false);
                    assertCopiedResults(activity);
                    TextView log = activity.findViewById(R.id.log);
                    assertTrue(log.getText().toString().contains("[PASS] runner/first"));
                });
            } finally {
                release.countDown();
            }
            assertEquals(2, awaitSummary(true).pass);
            scenario.onActivity(activity -> {
                assertRunControls(activity, true);
                assertCopiedResults(activity);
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
        try (ActivityScenario<MainActivity> scenario = ActivityScenario.launch(MainActivity.class)) {
            try {
                assertTrue(start(runner));
                assertTrue(waiting.await(5, TimeUnit.SECONDS));
                assertEquals(TestResult.Status.TIMEOUT, awaitSummary(false).results.get(0).status);
                assertFalse(start(new TestRunner()));
                scenario.recreate();
                scenario.onActivity(activity -> {
                    assertRunControls(activity, false);
                    assertCopiedResults(activity);
                    TextView log = activity.findViewById(R.id.log);
                    assertTrue(log.getText().toString().contains("[TIMEOUT] runner/uninterruptible"));
                });
            } finally {
                release.countDown();
            }
            assertEquals(1, awaitSummary(true).fail);
            assertFalse(runner.hasActiveWorker());
            scenario.onActivity(activity -> assertRunControls(activity, true));
        }
        TestRunner retry = new TestRunner("arthook-runner-test");
        retry.add("runner", "retry", () -> {});
        assertTrue(start(retry));
        assertEquals(1, awaitSummary(true).pass);
    }
}
