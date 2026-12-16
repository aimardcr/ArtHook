# arthook test suite

Android app that exercises arthook against 68 scenarios across 10
categories. Pass/fail signal feeds back into arthook regressions.

## Running

1. Open this `tests` directory in Android Studio, or build the APK from
   the command line:

       ./gradlew.bat :app:assembleDebug

   The APK is at `app/build/outputs/apk/debug/app-debug.apk`.

2. Install on a device or emulator (API 26+, arm64-v8a recommended):

       adb install -r app/build/outputs/apk/debug/app-debug.apk
       adb shell am start -n com.ak4ne.arthooktest/.MainActivity

3. In the app:
   - **Run all** runs the full suite (~30s on a modern device).
   - Per-category buttons run a single category.
   - **Copy results** copies the log as plain text. During and after a run
     it includes the current summary, device model, API level, loaded ABI,
     process bitness and page size. The ABI reads `unknown` until the
     test library loads.

   Only one manual run can use the process at a time. Rotating the screen
   preserves progress and results while the process stays alive. If a timed-out
   case keeps running, the app rejects another run until that worker exits.

4. To scrape results from `adb logcat`:

       adb logcat -s arthook-test:I arthook:I

   The runner emits a parseable summary line:

       arthook-test: SUMMARY pass=68 fail=0 skip=0 total=68

To run the headless suite on every connected device from Windows:

    .\run-matrix.ps1 -Variant release

Pass `-Serials emulator-5554,emulator-5562` to select devices or `-SkipBuild`
to reuse existing APKs. The table includes the ABI of the loaded test library,
process bitness, page size in bytes and counts for the selected cases. The
script exits nonzero if any case fails or skips, or if results are missing.
If Android cancels instrumentation with a `shortMsg`, the script prints
that message and leaves the counts blank. A crashed run has no valid
total. The script does not write a matrix report into the repository.

The matrix checks the installed app and test APK against `-Variant` before
running cases. In this project only debug builds set
[`FLAG_DEBUGGABLE`](https://developer.android.com/reference/android/content/pm/ApplicationInfo#FLAG_DEBUGGABLE).
If either build differs or an older test APK omits the build information,
the matrix rejects the result. Rebuild both APKs without `-SkipBuild`.
This check distinguishes debug from release. It cannot distinguish two
revisions of the same build type.

Automatic discovery selects devices that ADB lists as `device`. If you
select an emulator with `-Serials` while it is listed as `offline`, the
matrix waits for ADB to connect. An unknown serial or an unauthorized
device fails immediately.

The default 240-second wait covers the ADB connection, Android boot and
the package, activity and window services. During a framework restart,
package and activity can respond before the settings provider is ready
for an APK install. Android's
[`SystemServer`](https://android.googlesource.com/platform/frameworks/base/+/android-17.0.0_r2/services/java/com/android/server/SystemServer.java)
publishes the window service after installing system providers.

Set `-BootWaitSeconds 0` to check once. When ADB exposes the process ID of
`system_server` before installation, the matrix requires the same process
to be present when the run ends. A later system restart can still go
undetected.

Use `-Only app_only` to run the 67 app and runtime checks together in one
process. This selection excludes the separate TLS example. The default
suite still has 68 cases. Both selections fail on any missed or skipped
case.

    .\run-matrix.ps1 -Variant release -Only app_only

The app-only matrix announces each case before starting it. If Android
cancels instrumentation, the warning includes the last case announced.
An asynchronous crash can originate in an earlier case or another thread.

Pass a single case name to `-Only` to isolate it. This example selects the
32-bit build on an emulator that supports both x86 and x86_64.

    .\run-matrix.ps1 -Serials emulator-5568 -Abi x86 -Only print_layout_and_device

`-Abi` requests an ABI when installing both APKs. Android can retain a prior
ABI override during an update. If the loaded library differs from the request,
the matrix reports a failure even when the selected case passes. Use a fresh
emulator instance for a clean comparison.

## ART runtime controls

Run these controls in a fresh instrumentation process on each device.
The selector runs 20 cases without initializing ArtHook. It leaves the
68-case default suite and the 67-case app-only selection unchanged.

```powershell
.\run-matrix.ps1 -Variant debug -Only art_only
.\run-matrix.ps1 -Variant release -Only art_only
```

The 13 managed cases cover repeated and concurrent calls, reflection,
class initialization and failure, separate class loaders for the same APK,
constructors and private methods, virtual method handles, interface defaults,
generic bridges, array copies, exceptions and monitor contention. They include
the three [Java controls](#checking-the-original-java-methods).

Seven JNI cases use a separate `libartbaseline.so` with no ArtHook dependency.
They check the loaded ABI and pointer width, primitive argument bits,
UTF-16 and null strings, a global reference across a GC request, exceptions
from Java callbacks, native thread attachment and concurrent JNI calls.
See Android's [JNI guidance](https://developer.android.com/ndk/guides/jni-tips)
for thread and reference lifetimes.

The runner prints the OS build ID and, on API 30 and later, queries the
installed ART APEX package and version code. Missing module metadata is
reported separately from test failures. Use the loaded ABI in the results
table when comparing 32-bit and 64-bit processes on the same image.

For a second ABI, `artFixtureAbi` builds an APK containing only the
requested JNI fixture. The package manager can select that ABI without
setting an install override. For example, to exercise a 32-bit process on
a phone that supports both ARM ABIs, replace `DEVICE_SERIAL` below.

```powershell
.\gradlew.bat :app:assembleRelease :app:assembleReleaseAndroidTest -ParthookTestRelease=true -PartFixtureAbi=armeabi-v7a
.\run-matrix.ps1 -Variant release -Only art_only -Serials DEVICE_SERIAL -SkipBuild
```

Check the loaded ABI in the table. The fixture build uses the same app ID
and output paths as the normal test app, and omits the hook bridge.
The launcher shows the fixture ABI and instructions in place of the manual
tests. Before installing, the matrix checks that the app APK contains the
library for the selected suite and any ABI requested with `-Abi`.
When invoking `HookSuiteTest` directly on a fixture, pass `-e only art_only`.
Rebuild and reinstall the universal APKs afterwards with
`.\run-matrix.ps1 -Variant release -Only art_only -Serials DEVICE_SERIAL`.
If the fixture cannot load, the ABI check fails and the six dependent
JNI cases report skips.

The [runtime results](TESTING.md#art-runtime-controls) describe ordinary
Java and JNI behavior. Repeated calls do not prove JIT compilation, and
a GC request does not prove object movement. Hook dispatch requires
separate evidence.

## Checking the test app

After the matrix installs the app and its test APK, run these eight checks
separately in PowerShell. Replace `emulator-5554` with the same ADB serial
you used for the matrix. Keep the screen awake and unlocked during these
checks. [ActivityScenario.recreate](https://github.com/android/android-test/blob/main/core/java/androidx/test/core/app/ActivityScenario.java)
waits for the activity to resume, which can time out behind the lock screen.

```powershell
$classes = @(
    'com.ak4ne.arthooktest.ManualRunTest'
    'com.ak4ne.arthooktest.TestRunnerTimeoutTest'
    'com.ak4ne.arthooktest.MainActivityLayoutTest'
) -join ','
$runner = 'com.ak4ne.arthooktest.test/androidx.test.runner.AndroidJUnitRunner'
adb -s emulator-5554 shell am instrument -w -e class $classes $runner
```

`OK (8 tests)` covers activity recreation, timeouts, cancellation, layout
and theme contrast. These checks run separately from the 67 app-only cases
and do not establish device compatibility on their own.

### Checking native packaging

The test app inherits the library's CMake link settings. After each 64-bit
link the build checks every ELF load segment for at least 16 KiB alignment
with the NDK's `llvm-readelf`. The installed APK needs separate verification.
On a device with both APKs installed, run the following checks in PowerShell.

```powershell
$runner = 'com.ak4ne.arthooktest.test/androidx.test.runner.AndroidJUnitRunner'
$packaging = 'com.ak4ne.arthooktest.NativePackagingTest'
adb -s emulator-5554 shell am instrument -w -e class $packaging $runner
```

The two checks use the build's declared ABI selection. A normal APK must
contain matching sets of ABIs for `libartbaseline.so` and `libarthooktest.so`.
With `-PartFixtureAbi`, the APK must contain only the selected ABI of
`libartbaseline.so` and omit `libarthooktest.so`.

`OK (2 tests)` confirms that the app class loader can find the expected
libraries for this process. The checks also verify that each copy is
uncompressed and page aligned. The 64-bit entries must be 16 KiB aligned
even on a 4 KiB phone. Neither check loads a native library.

### Checking the original Java methods

Run the following command separately on the same installation. A fresh
instrumentation process lets the three controls exercise the Java methods
without initializing the native library.

```powershell
$runner = 'com.ak4ne.arthooktest.test/androidx.test.runner.AndroidJUnitRunner'
$baseline = 'com.ak4ne.arthooktest.JavaBaselineTest'
adb -s emulator-5554 shell am instrument -w -e class $baseline $runner
```

`OK (3 tests)` covers direct and reflective calls before and after repeated
use, mixed arguments and concurrent calls. A passing baseline leaves any
failures in the app-only suite unresolved.

## Categories

| Category    | Focus |
|-------------|-------|
| Methods     | Each ArtMethod kind: static/instance, primitive/object, final class, package-private, private, protected, constructor, long/double args, double return, 8-arg stack pass, void/null return, throws, static-initializer interaction |
| Modifiers   | synchronized, final, abstract, native + RegisterNatives, interface default, parent/child polymorphism |
| Concurrency | already-hooked / not-hooked status, hook-unhook-hook cycle, 8-thread install, 8×10 000 concurrent invocations |
| Backup      | Backup returns original, wrap pattern, cross-thread, 1000-call loop |
| Args        | All 8 primitive types, null object, 1 MB string, mixed-null object array |
| Lifecycle   | Hook uncalled method, hook after JIT warm-up, JIT-warm a caller after hook |
| Failure     | Bogus class/method/signature, null replacement, Initialize twice, hook abstract |
| Resources   | File descriptor growth, active hook count, resident memory growth |
| Diagnostics | Initialization status, loaded ABI, process bitness, page size and device fingerprint |

## Interpreting results

- **PASS**: arthook handled the scenario correctly.
- **FAIL**: an unmet compatibility requirement or regression; include the
  logcat line when investigating.
- **TIMEOUT**: a failed case that did not finish within its limit. The runner
  stops, then marks the remaining cases SKIP because the worker may still be
  executing the timed-out call.
- **SKIP**: scenario not exercised. See `TESTING.md` for what each skip
  reason means. The headless instrumentation suite treats skips as an unmet
  compatibility check; the on-screen runner still lists them separately.

Possible SKIPs:

- `static_initializer_interaction`, only runs on the first launch of
  the process; rerunning the suite re-skips.
- `constructor_init`, if ART rejects hooking the constructor on that build.
- Resource checks, if either file descriptor or resident memory reading is unavailable.

`hook_after_jit_warmup` and `warmup_caller_after_hook` report FAIL if a
hooked call misses, including when the JIT retained an inlined original.

## Multi-ABI

The Gradle build compiles for `arm64-v8a`, `armeabi-v7a`, `x86_64`,
and `x86` automatically. The installed APK selects the ABI matching
the device. To smoke-test a specific ABI on the emulator, install the
emulator image for that ABI and rerun.
