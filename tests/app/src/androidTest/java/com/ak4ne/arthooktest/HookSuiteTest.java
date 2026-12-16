package com.ak4ne.arthooktest;

import android.app.Instrumentation;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.Bundle;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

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

import org.junit.Test;
import org.junit.runner.RunWith;

import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;

/** Headless driver for the full suite; a missed hook is a failure even when known. */
@RunWith(AndroidJUnit4.class)
public class HookSuiteTest {
    private static final int STATUS_IN_PROGRESS = 2;

    private static void report(String line) {
        Bundle status = new Bundle();
        status.putString(Instrumentation.REPORT_KEY_STREAMRESULT, "\n" + line + "\n");
        InstrumentationRegistry.getInstrumentation().sendStatus(STATUS_IN_PROGRESS, status);
    }

    private static String variant(ApplicationInfo app) {
        return (app.flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0 ? "debug" : "release";
    }

    private static void checkBuild(String expected) throws PackageManager.NameNotFoundException {
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Context test = instrumentation.getContext();
        String appBuild = variant(instrumentation.getTargetContext().getApplicationInfo());
        // Oreo's instrumentation context omits application flags. On Android 15,
        // archive parsing can also omit FLAG_DEBUGGABLE. Query the installed package.
        String testBuild = variant(test.getPackageManager().getApplicationInfo(test.getPackageName(), 0));
        report("ARTHOOK_BUILD app=" + appBuild + " test=" + testBuild);
        assertEquals("App and test APK builds differ", appBuild, testBuild);
        if (expected != null) assertEquals("Unexpected app build", expected, appBuild);
    }

    @Test
    public void runArtHookSuite() throws PackageManager.NameNotFoundException {
        Bundle args = InstrumentationRegistry.getArguments();
        boolean matrix = "true".equals(args.getString("matrix"));
        if (matrix) checkBuild(args.getString("expectedVariant"));
        String only = args.getString("only");
        boolean appOnly = "app_only".equals(only);

        TestRunner r = new TestRunner();
        // A separate process and fixture library keep the ART controls
        // independent of the app's native initialization and all hook cases.
        if ("art_only".equals(only)) {
            ArtRuntimeChecks.register(r);
            runSelected(r, r.entries(), matrix, true);
            return;
        }

        Context app = InstrumentationRegistry.getInstrumentation().getTargetContext();
        assertEquals("Single-ABI fixture requires -e only art_only. Install the universal APK for other tests.",
                "universal", app.getString(R.string.art_fixture_abi));

        MethodKindTests.register(r);
        ModifierTests.register(r);
        ConcurrencyTests.register(r);
        ConcurrencyTests.registerQuiescentUnhook(r);
        BackupTests.register(r);
        ArgTests.register(r);
        LifecycleTests.register(r);
        FailureTests.register(r);
        ResourceTests.register(r);
        if (!appOnly) SslBypassTests.register(r);
        DiagnosticTests.register(r);

        List<TestRunner.Entry> selected = r.entries();
        // Keep the original instrumentation selector working for existing scripts.
        if ("trampoline_pages_free_after_unhook".equals(only))
            only = ResourceTests.ACTIVE_HOOK_COUNT;
        if ("unhook_during_active_caller".equals(only) ||
            "native_passthrough_during_active_caller".equals(only)) {
            ConcurrencyTests.registerActiveUnhookStress(r);
        }
        if ("backup_during_concurrent_gc".equals(only)) BackupTests.registerGcStress(r);
        if ("install_during_concurrent_gc".equals(only)) BackupTests.registerInstallGcStress(r);
        if ("backup_after_unhook_gc".equals(only)) BackupTests.registerPostUnhookGcStress(r);
        if ("typed_backup_during_gc".equals(only)) BackupTests.registerTypedGcStress(r);
        if ("interface_default_dispatch_paths".equals(only))
            ModifierTests.registerDefaultDispatchDiagnostics(r);
        if ("long_lived_copied_default".equals(only))
            ModifierTests.registerLongLivedCopiedDiagnostic(r);
        if ("backup_holder_growth".equals(only)) ResourceTests.registerHolderGrowth(r);
        if (!appOnly && only != null && !only.isEmpty()) {
            selected = new ArrayList<>();
            for (TestRunner.Entry entry : r.entries()) {
                if (entry.name.equals(only)) selected.add(entry);
            }
            assertEquals("Unknown test: " + only, 1, selected.size());
        }
        runSelected(r, selected, matrix, appOnly);
    }

    private static void runSelected(TestRunner r, List<TestRunner.Entry> selected,
                                    boolean matrix, boolean announceCases) {
        assertFalse("No compatibility cases selected", selected.isEmpty());
        // A native abort prevents the final summary from reaching the host.
        TestRunner.Summary s = r.run(selected, null, matrix && announceCases
                ? name -> report("ARTHOOK_START " + name) : null);
        if (matrix) {
            report("ARTHOOK_RESULT " + TestEnvironment.describe()
                    + " pass=" + s.pass + " fail=" + s.fail + " skip=" + s.skip
                    + " total=" + s.total());
        }

        // Embed each failure and skip reason in the assertion message.
        StringBuilder sb = new StringBuilder(
                "arthook suite (pass=" + s.pass + " fail=" + s.fail + " skip=" + s.skip + ")");
        for (TestResult t : s.results) {
            if (t.status == TestResult.Status.FAIL || t.status == TestResult.Status.TIMEOUT)
                sb.append("\n  ").append(t.status).append(' ')
                  .append(t.category).append('/').append(t.name)
                  .append(": ").append(t.reason);
        }
        for (TestResult t : s.results) {
            if (t.status == TestResult.Status.SKIP)
                sb.append("\n  SKIP ").append(t.category).append('/').append(t.name)
                  .append(": ").append(t.reason);
        }
        assertEquals("Missing test results", selected.size(), s.total());
        assertEquals(sb.toString(), 0, s.fail + s.skip);
    }
}
