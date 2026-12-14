package com.ak4ne.arthooktest;

import android.os.Handler;
import android.os.Looper;

import androidx.annotation.MainThread;
import androidx.lifecycle.LiveData;
import androidx.lifecycle.MutableLiveData;

import com.ak4ne.arthooktest.testkit.TestResult;
import com.ak4ne.arthooktest.testkit.TestRunner;

import java.util.ArrayList;
import java.util.List;

/** One manual run per process. All UI state changes happen on the main thread. */
final class ManualRun {
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final MutableLiveData<ManualRun> current = new MutableLiveData<>();

    private final TestRunner runner;
    final int total;
    final List<TestResult> results = new ArrayList<>();
    TestRunner.Summary summary;

    private ManualRun(TestRunner runner, int total) {
        this.runner = runner;
        this.total = total;
    }

    static LiveData<ManualRun> state() { return current; }

    @MainThread
    static boolean start(TestRunner runner, List<TestRunner.Entry> entries) {
        ManualRun previous = current.getValue();
        if (previous != null && (previous.summary == null || previous.runner.hasActiveWorker()))
            return false;

        ManualRun run = new ManualRun(runner, entries.size());
        current.setValue(run);
        Thread driver = new Thread(() -> {
            TestRunner.Summary summary = runner.run(entries, (result, index, total) ->
                    MAIN.post(() -> {
                        run.results.add(result);
                        current.setValue(run);
                    }));
            MAIN.post(() -> {
                run.summary = summary;
                current.setValue(run);
            });
        }, "arthook-test-driver");
        driver.setDaemon(true);
        driver.start();
        return true;
    }
}
