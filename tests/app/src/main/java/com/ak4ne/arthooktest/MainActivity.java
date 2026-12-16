package com.ak4ne.arthooktest;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Build;
import android.os.Bundle;
import android.text.SpannableStringBuilder;
import android.text.style.ForegroundColorSpan;
import android.view.View;
import android.widget.Button;
import android.widget.GridLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import androidx.annotation.ColorRes;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;

import com.ak4ne.arthooktest.testkit.TestEnvironment;
import com.ak4ne.arthooktest.testkit.TestResult;
import com.ak4ne.arthooktest.testkit.TestRunner;
import com.ak4ne.arthooktest.tests.ArgTests;
import com.ak4ne.arthooktest.tests.BackupTests;
import com.ak4ne.arthooktest.tests.ConcurrencyTests;
import com.ak4ne.arthooktest.tests.DiagnosticTests;
import com.ak4ne.arthooktest.tests.FailureTests;
import com.ak4ne.arthooktest.tests.LifecycleTests;
import com.ak4ne.arthooktest.tests.MethodKindTests;
import com.ak4ne.arthooktest.tests.ModifierTests;
import com.ak4ne.arthooktest.tests.ResourceTests;
import com.ak4ne.arthooktest.tests.SslBypassTests;

import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

public class MainActivity extends AppCompatActivity {

    private TestRunner    runner;
    private TextView      summary;
    private TextView      log;
    private ScrollView    logScroll;
    private final SpannableStringBuilder logBuffer = new SpannableStringBuilder();
    private ManualRun displayedRun;
    private int displayedResults;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
        setContentView(R.layout.activity_main);

        // Edge-to-edge is forced on Android 15+; inset the root by the system
        // bars (+ cutout) so they don't overlap the summary and buttons.
        View root = findViewById(R.id.root);
        final int pl = root.getPaddingLeft(), pt = root.getPaddingTop(),
                  pr = root.getPaddingRight(), pb = root.getPaddingBottom();
        ViewCompat.setOnApplyWindowInsetsListener(root, (v, insets) -> {
            Insets bars = insets.getInsets(
                    WindowInsetsCompat.Type.systemBars() | WindowInsetsCompat.Type.displayCutout());
            v.setPadding(pl + bars.left, pt + bars.top, pr + bars.right, pb + bars.bottom);
            return insets;
        });

        summary   = findViewById(R.id.summary);
        log       = findViewById(R.id.log);
        logScroll = findViewById(R.id.log_scroll);
        findViewById(R.id.btn_copy).setOnClickListener(this::copyToClipboard);

        appendDevice();
        String fixtureAbi = getString(R.string.art_fixture_abi);
        if ("universal".equals(fixtureAbi)) {
            setUpManualTests();
        } else {
            findViewById(R.id.btn_run_all).setVisibility(View.GONE);
            summary.setText(R.string.fixture_summary);
            appendLine(getString(R.string.fixture_instructions, fixtureAbi), R.color.log_info);
        }
        refreshLog();
        ManualRun.state().observe(this, this::showRun);
    }

    private void setUpManualTests() {
        runner = new TestRunner();
        MethodKindTests.register(runner);
        ModifierTests.register(runner);
        ConcurrencyTests.register(runner);
        ConcurrencyTests.registerQuiescentUnhook(runner);
        BackupTests.register(runner);
        ArgTests.register(runner);
        LifecycleTests.register(runner);
        FailureTests.register(runner);
        ResourceTests.register(runner);
        SslBypassTests.register(runner);
        DiagnosticTests.register(runner);

        findViewById(R.id.btn_run_all).setOnClickListener(v -> runAsync(runner.entries()));

        GridLayout catButtons = findViewById(R.id.cat_buttons);
        for (String cat : categoriesInOrder()) {
            Button b = new Button(this);
            b.setText(cat);
            b.setAllCaps(false);
            b.setOnClickListener(v -> runAsync(runner.byCategory(cat)));
            GridLayout.LayoutParams lp = new GridLayout.LayoutParams();
            lp.width = 0;
            lp.height = LinearLayout.LayoutParams.WRAP_CONTENT;
            lp.columnSpec = GridLayout.spec(GridLayout.UNDEFINED, 1, 1f);
            lp.rowSpec    = GridLayout.spec(GridLayout.UNDEFINED, 1, 1f);
            b.setLayoutParams(lp);
            catButtons.addView(b);
        }

        appendLine("registered " + runner.entries().size() + " tests across "
                   + categoriesInOrder().size() + " categories.", R.color.log_info);
    }

    private void appendDevice() {
        appendLine(Build.MANUFACTURER + " " + Build.MODEL + ", API " + Build.VERSION.SDK_INT,
                R.color.log_info);
    }

    private Set<String> categoriesInOrder() {
        Set<String> s = new LinkedHashSet<>();
        for (TestRunner.Entry e : runner.entries()) s.add(e.category);
        return s;
    }

    private void runAsync(List<TestRunner.Entry> entries) {
        if (!ManualRun.start(runner, entries))
            Toast.makeText(this, R.string.test_still_running, Toast.LENGTH_SHORT).show();
    }

    private void showRun(ManualRun run) {
        boolean newRun = displayedRun != run;
        if (newRun) {
            displayedRun = run;
            displayedResults = 0;
            logBuffer.clear();
            appendDevice();
            appendLine(run.total + (run.total == 1 ? " test selected" : " tests selected"),
                    R.color.log_run);
        }
        if (newRun || displayedResults < run.results.size()) {
            while (displayedResults < run.results.size()) {
                TestResult result = run.results.get(displayedResults++);
                appendLine(result.toString(), colorFor(result.status));
            }
            refreshLog();
        }
        TestRunner.Summary s = run.summary;
        if (!newRun && s == null) return;
        findViewById(R.id.btn_run_all).setEnabled(run.readyForNextRun);
        GridLayout categories = findViewById(R.id.cat_buttons);
        for (int i = 0; i < categories.getChildCount(); i++)
            categories.getChildAt(i).setEnabled(run.readyForNextRun);
        if (s == null) {
            summary.setText(R.string.running);
        } else {
            String counts = getString(R.string.test_summary, s.pass, s.total(), s.fail, s.skip);
            summary.setText(run.readyForNextRun ? counts : getString(R.string.waiting_for_test, counts));
        }
    }

    @ColorRes
    private static int colorFor(TestResult.Status st) {
        switch (st) {
            case PASS: return R.color.log_pass;
            case FAIL:
            case TIMEOUT: return R.color.log_fail;
            case SKIP: return R.color.log_skip;
            default: return R.color.log_info;
        }
    }

    private void appendLine(String s, @ColorRes int color) {
        int start = logBuffer.length();
        logBuffer.append(s).append('\n');
        logBuffer.setSpan(new ForegroundColorSpan(getColor(color)), start, logBuffer.length(),
                          android.text.Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
    }

    private void refreshLog() {
        log.setText(logBuffer);
        logScroll.post(() -> logScroll.fullScroll(View.FOCUS_DOWN));
    }

    ClipData resultsClip() {
        String text = logBuffer.toString();
        if (displayedRun != null)
            text = TestEnvironment.describe() + "\n" + summary.getText() + "\n" + text;
        return ClipData.newPlainText("arthook-test results", text);
    }

    private void copyToClipboard(View v) {
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(resultsClip());
            Toast.makeText(this, R.string.results_copied, Toast.LENGTH_SHORT).show();
        }
    }
}
