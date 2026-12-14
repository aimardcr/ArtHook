# Test catalog

What each test category checks, and what SKIP reasons mean.

To exercise the write-then-execute trampoline fallback even on devices that
permit RWX mappings, build with `./gradlew assembleDebug -PforceRxTrampolines=true`
and run the instrumentation suite. A normal build tests the pooled RWX path
where the device permits it.

To test release dispatch, build with
`./gradlew assembleRelease assembleReleaseAndroidTest -ParthookTestRelease=true`.
The test app signs its release variant with the local debug key so both APKs
can be installed with `adb install -r`. Run the instrumentation component
`com.ak4ne.arthooktest.test/androidx.test.runner.AndroidJUnitRunner`.

## Android build and packaging results

On 2026-12-14 the test app used NDK 27.0.12077973 and CMake 3.22.1. Both
variants passed `zipalign -c -P 16 4`. Every load segment in the packaged
ARM64 and x86_64 libraries had 16 KiB alignment. ARM32 and x86 retained
4 KiB alignment. A separate CMake consumer with NDK r27 went from 4 KiB to
16 KiB on both 64-bit ABIs when the flags moved to the library target.

The devices were the Moto G Pure (API 31, ARM32), the 2409FPCC4G (API 36,
ARM64), three x86 emulators (API 26, 27, 28) and three x86_64 emulators
(API 31, 35, 37). The API 37 emulator used 16 KiB pages.

| Independent checks on eight targets | Debug | Release |
|---|---:|---:|
| [Installed APK packaging](README.md#checking-native-packaging) | 16/16 | 16/16 |
| [Original Java methods](README.md#checking-the-original-java-methods) | 24/24 | 24/24 |
| [Runner and UI](README.md#checking-the-test-app) | 64/64 | 64/64 |

These checks ran without initializing ArtHook. They leave the runtime
compatibility results and unresolved failures below unchanged.

## ART runtime controls

On 2026-12-14, [`-Only art_only`](README.md#art-runtime-controls) ran 13
managed cases and seven JNI cases per process. This selection uses
`libartbaseline.so` and leaves ArtHook uninitialized. The results describe
the app's original methods and its JNI fixture. They do not establish
hook compatibility or resolve the release failures in the next section.

Across 20 device and ABI combinations, the controls passed **400/400 in debug**
and **400/400 in release**. Each listed ABI contributed one verified
20-case run per build. Pages were 4 KiB except on API 37, which used 16 KiB.
The ART column records the package name and version code from Package
Manager when available. A version code alone does not identify the OS build.

| API | Device | Android build ID | ART package and version code | Loaded ABI |
|---:|---|---|---|---|
| 26 | Emulator | `OSR1.180418.026` | Unavailable | x86 |
| 27 | Emulator | `OSM1.180201.023` | Unavailable | x86 |
| 28 | Emulator | `PSR1.180720.012` | Unavailable | x86 |
| 29 | Emulator | `QSR1.210820.001` | Unavailable | x86, x86_64 |
| 30 | Emulator | `RSR1.210722.013.A2` | `com.android.art` 1 | x86, x86_64 |
| 31 | Moto G Pure | `S3RH32.20-42-10-14` | `com.google.android.art` 371000140 | armeabi-v7a |
| 31 | Emulator | `SE1A.220826.006.A1` | `com.android.art` 319999900 | x86_64 |
| 32 | Emulator | `SE1B.240122.005` | `com.android.art` 319999900 | x86_64 |
| 33 | Emulator | `TE1A.240213.009` | `com.google.android.art` 331711080 | x86_64 |
| 34 | Emulator | `UE1A.230829.050` | `com.google.android.art` 340818082 | x86_64, arm64-v8a |
| 35 | Emulator | `AE3A.240806.043` | `com.google.android.art` 350820300 | x86_64, arm64-v8a |
| 36 | 2409FPCC4G | `BP2A.250605.031.A3` | `com.google.android.art` 373041800 | armeabi-v7a, arm64-v8a |
| 36 | Emulator | `BE2A.250530.026.D1` | `com.android.art` 360499999 | x86_64 |
| 37 | Emulator | `CP41.260831.015` | `com.google.android.art` 372899999 | x86_64, arm64-v8a |

The ARM64 emulator entries used the ARM64 JNI fixture on x86_64 system
images that advertised both ABIs. The two phones provide the physical
device results. Interrupted ADB runs and mismatched ABIs were rejected
and repeated before counting a configuration.

Extra runs with [CheckJNI](https://developer.android.com/ndk/guides/jni-tips)
passed on API 29 (x86 and x86_64) and API 36 (x86_64) in both builds.
Each process logged that JNI checking was active. These repeats are
excluded from the matrix totals.

Two installation details affected the measurements.

- On API 30 an update requested x86 but loaded x86_64. The matrix rejected
  that run. A fresh emulator session loaded x86.
- On the API 36 phone, launching 32-bit instrumentation against an ARM64
  installation passed the 13 managed cases but attempted to load a 64-bit
  JNI library. The runner reported one load failure and six dependent
  skips. Building the app with `-PartFixtureAbi=armeabi-v7a` passed all 20
  cases. Reinstalling the universal APK restored ARM64 with no ABI override.

## App-only compatibility results

[`-Only app_only`](README.md) runs 67 cases in one process and excludes
the separate TLS example. Each revision covered API 26–37 and the same
two phones. The totals count the first run per target and build. No cases
were skipped.

| Revision | Emulators | Phones | Debug passes | Release passes | [Runner checks](README.md#checking-the-test-app) |
|---|---:|---:|---:|---:|---:|
| `222dddf` | 14 | 2 | 1,072/1,072 | 984/1,072 | 128/128 in release |
| `92e12bf` | 14 | 2 | 1,072/1,072 | 986/1,072 | 128/128 per build |
| `1ff3e01` | 30 | 2 | 2,144/2,144 | 1,950/2,144 | 160/160 per build |

At `222dddf`, the matrix verified the installed build type for both APKs.
The [Java controls](README.md#checking-the-original-java-methods) passed
48/48 in each build. The app-only suite still reported 88 release assertion
failures on six emulator configurations at API 26–30. The two fewer passes
compared with `92e12bf` were on API 30 x86, within its observed range.
The controls and runner checks are separate from the compatibility totals.

**One additional API 27 x86 release run at `1ff3e01` crashed.** On
`OSM1.180201.023`, ART's Profile Saver aborted with `SIGABRT` during
`concurrent_install_8_threads`.
The [Android 8.1 check](https://android.googlesource.com/platform/art/+/android-8.1.0_r1/runtime/jit/profile_saver.cc#359)
expects a zero counter on a native method. The crash log reported 11.
There was no suite total for that run. Three immediate retries completed
at 63/67. The cause of the counter change remains unconfirmed.

The table below gives release passes out of 67 per process across all
revisions, including repeat runs. A single build ID can cover both an
x86-only image and an x86_64 image running a 32-bit app.

| API | Emulator builds | x86 | x86_64 |
|---|---|---:|---:|
| 26 | `OSR1.180418.004` | 63 | 63 |
| 26 | `OSR1.180418.026` | 63–64 | 63–64 |
| 27 | `OSM1.180201.023` | 63, also one crash | 63 |
| 28 | `PSR1.180720.012`, `PSR1.180720.122` | 66 | 66 |
| 29 | `QSR1.210820.001`, `QSR1.211112.011` | 40–42 | 40–42 |
| 30 | `RSR1.210722.013.A2` | 40–42 | 67 |
| 30 | `RSR1.240422.006` | 40 | 67 |
| 31–32 | `SE1A.220826.006.A1`, `SE1B.240122.005` | Untested | 67 |
| 33–34 | `TE1A.240213.009`, `UE1A.230829.050` | Untested | 67 |
| 35 | `AE3A.240806.043` with 4 KiB and 16 KiB pages | Untested | 67 |
| 36 | `BE2A.250530.026.D1` (4 KiB), `BE2A.250530.026.F3` (16 KiB) | Untested | 67 |
| 37 | `CP41.260831.015`, 16 KiB pages | Untested | 67 |

Both phones passed 67/67 in release on 4 KiB pages. The Moto G Pure ran
API 31 with `armeabi-v7a`. The 2409FPCC4G ran API 36 with `arm64-v8a`.

On API 30 build `RSR1.210722.013.A2`, three release runs at `92e12bf`
passed 42, 40 and 40 cases in x86 and all 67 each time in x86_64.
The installed app and test APK hashes matched across all six runs.

On API 26 and 27, both warm-up cases and both concurrent caller checks
failed individually on the dual-ABI images. On API 28 only
`hook_after_jit_warmup` failed.

On API 29 and 30, 27 distinct cases failed in at least one release run.
Running each in a fresh process reproduced the same 20 failures on both
API 29 builds in both process sizes and on both API 30 builds in x86.
All 27 passed in x86_64 on API 30. Even `instance_int_arg`, which has no
warm-up loop, returned the original `11` on the affected configurations.
The package manager reported `speed-profile` throughout. This
[profile-dependent compiler setting](https://android.googlesource.com/platform/art/+/android-10.0.0_r1/runtime/compiler_filter.h)
does not identify which calls ART compiled or inlined.

## Methods

| Test | What it verifies |
|---|---|
| `static_int_add` | Static method, two `int` args, `int` return. Hook fires once, backup not exercised, restoration after unhook. |
| `static_void_no_args` | Static method with no args and `void` return. Hook suppresses the body (observable via a static counter on Targets). |
| `instance_int_arg` | Instance method, one `int` arg. Verifies arg pass-through into the hook. |
| `instance_string_concat` | Instance method, `String` arg and return. Verifies object-typed args and references stay valid in the hook. |
| `final_class_method` | Method on a `final` class. Final classes can't be subclassed but ART still stores the method in their `methods_` array; arthook should hook them like any other. |
| `long_double_int_args` | Mixed 64-bit argument passing, `long` (8B), `double` (8B in FP reg), `int` (4B). Catches arm32 64-bit register-pair bugs and arm64 mixed GP/FP regs. |
| `double_return_many_doubles` | Four `double` args and a `double` return. Catches FP-return-register usage bugs. |
| `eight_int_args_stack_passed` | Eight `int` args, on arm64, exceeds x0..x7 + thiz, forcing stack-passed args through ART's bridge. |
| `returns_null` | Object-returning method that returns null. Hook also returns null. |
| `throws_exception_propagates` | Method that throws `RuntimeException`. Hook throws its own; verifies exception machinery still works. |
| `package_private_class` | Hooks a method on a non-public class via reflection. |
| `private_method` | Hooks a `private` method through a public wrapper that calls it. |
| `protected_method` | Hooks a `protected` method through a same-class accessor. |
| `constructor_init` | Hooks `<init>`. SKIPs gracefully if ART rejects. When it works, the body is suppressed (fields remain at defaults). |
| `static_initializer_interaction` | Hooks a static method that is called from another class's `<clinit>`. Uses reflective Class.forName(name, false) + `arthook::HookReflected` to install before the class is initialized. **SKIPs on rerun** because once a class's `<clinit>` has run it can't run again in the same process. |

## Modifiers

| Test | What it verifies |
|---|---|
| `synchronized_method` | Hook intercepts and `Thread.holdsLock(receiver)` is true inside the replacement; original behavior returns after unhook. |
| `final_method` | Final on the method itself (not the class). |
| `abstract_method_graceful` | Abstract method has no callable body. ArtHook returns `kUnsupportedTarget`; the concrete subclass override still runs normally. |
| `native_registered_via_register_natives` | Native method explicitly bound by `RegisterNatives`. Hook replaces the JNI binding; backup is the original C function pointer. |
| `native_lazy_before_first_call` | Unbound JNI lookup stub is rejected as a backup without modifying the method. A hook without backup works before binding; after unhook and normal resolution, a requested backup invokes the original JNI function. |
| `interface_default_method` | Java 8 interface `default` method on a concrete implementer. Verifies direct dispatch, backup invocation, restoration, and backup invocation after unhook. |
| `interface_default_reflected_rejected` | A reflected interface default has no concrete implementer, so `HookReflected()` returns `kUnsupportedTarget` without changing dispatch. |
| `interface_default_inherited` | Finds the copied default in a superclass when the requested class inherits it. |
| `interface_default_multiple` | Finds the requested copy in a class with a static initializer, declared methods, and two default interfaces without changing the other methods. |
| `interface_default_typed_backup` | Uses `Hooked::invoke()` for a default method and checks that a duplicate typed installation returns `kAlreadyHooked`. |
| `interface_default_replace` | Replaces the JNI callback on a copied default method while keeping its backup callable, then restores the method. |
| `parent_child_polymorphism` | Hook the child's vtable slot, call on parent, parent should be unaffected. Verifies we hook the right ArtMethod, not the shared one. |

`interface_default_dispatch_paths` is an opt-in diagnostic. It logs direct
Java, reflection, JNI virtual, and JNI nonvirtual results while a default
method is hooked. It helps identify whether ART dispatches through a copied
vtable method on a given device.

`long_lived_copied_default` is an opt-in regression gate. It keeps a copied
interface default hooked for eight seconds, long enough for ART's Profile
Saver to inspect the method. It passes on the Android 12 ARM32 and Android 16
ARM64 phones and the Android 17 x86_64 emulator. Use a disposable process
when testing an unverified ART build.

## Concurrency

| Test | What it verifies |
|---|---|
| `double_hook_returns_already_hooked` | Two `installHook` on the same {class,name,sig} → second returns `kAlreadyHooked` (status 5). |
| `unhook_not_hooked` | Unhook on a method that isn't hooked → `kNotHooked` (status 6). |
| `hook_unhook_hook_again` | Hook–unhook–hook cycle three times. Verifies state machine doesn't leak. |
| `concurrent_same_default_install` | Eight threads race to hook the same copied interface default for ten rounds; exactly one succeeds each round and the other seven receive `kAlreadyHooked`. |
| `lookup_class_init_reenters_from_child` | JNI lookup initializes a class whose initializer waits for a child thread to replace another hook's callback. Detects a global lifecycle lock held across app code. |
| `concurrent_invoke_8x10000` | 8 threads × 10 000 invocations of a hooked method = 80 000 fires expected. No missed hooks, no crashes. |
| `concurrent_install_8_threads` | 8 threads each install + uninstall their own (distinct) hook 50 times. Installation path is mutex-serialized; checking the mutex doesn't deadlock. |
| `jit_warmup_during_hook_install` | A second thread repeatedly invokes a method during JIT warmup while the hook is installed. The thread exits before unhook, avoiding ART's known in-flight JNI dispatch path. |
| `unhook_after_caller_quiesces` | Warm a caller while hooked, wait for it to exit, unhook, then run the same caller code again and verify the original result. Cleanup also unhooks after an assertion failure so later cases report their own results. |

In the earlier 68-case suite at `8708f95`, debug passed on both phones
and the API 26, 27, 28, 31, 35 and 37 emulators. Release passed on the
phones and the API 31, 35 and 37 emulators. The API 26 and 27 release
emulators each passed 64/68 and failed
`concurrent_invoke_8x10000`, `unhook_after_caller_quiesces`, and both lifecycle
JIT cases. The API 28 release emulator passed 67/68 and failed
`hook_after_jit_warmup`.

In the [Android 8.0](https://android.googlesource.com/platform/art/+/android-8.0.0_r4/compiler/optimizing/inliner.cc)
and [8.1](https://android.googlesource.com/platform/art/+/android-8.1.0_r1/compiler/optimizing/inliner.cc)
optimizing compilers, the inliner logs a failed `IsCompilable()` check
and continues evaluating the candidate. The corresponding check in
[Android 9](https://android.googlesource.com/platform/art/+/android-9.0.0_r1/compiler/optimizing/inliner.cc)
returns immediately. This source difference alone cannot establish whether
ART inlined a particular call on a device.

In both the full release suite and the isolated `hook_after_jit_warmup` case
on API 26, 27, and 28, reflection reaches the installed hook while the
warmed direct caller returns the original. The test warms and checks the
same caller, so it reproduces without depending on earlier suite cases.
On the API 26 and 27 x86 release emulators, the isolated case still failed
after forcing the owned test package through Android's `verify` and `speed`
[package compilation filters](https://android.googlesource.com/platform/frameworks/base/+/android-8.0.0_r4/services/core/java/com/android/server/pm/PackageManagerShellCommand.java).
Reflection returned the hook value and the direct caller returned `8` in
both modes. The test package was freshly reinstalled afterward. Neither
filter made this case pass on those images; the result alone does not identify
which compiled path caused the miss.

The opt-in `unhook_during_active_caller` stress case is excluded from normal
runs. It passed on both physical phones and selected emulators when ART's
bytecode dispatch probe selected the quick-proxy backend. The legacy backend
can still crash with active callers. Run the case on a disposable process with
`-e only unhook_during_active_caller` when validating a new ART build.

`native_passthrough_during_active_caller` is also opt-in. It keeps the
installed method native while repeatedly switching its JNI function between
the hook and a typed backup forwarder. It checks that both results remain
valid during active calls and that the final forwarder returns the original.

### Release warmed caller results

These results cover only `hook_after_jit_warmup` in the release test app.
Every observed miss returned `8` from the direct call and `1592594996` from
reflection. The app reported its loaded ABI and process bitness in each run.

| Device or image | API | Loaded ABI | Result |
|---|---|---|---|
| Emulator | 26–28 | x86 | Fail |
| Emulator `QSR1.210820.001` | 29 | x86 and x86_64 | Fail on both |
| Emulator `RSR1.210722.013.A2` | 30 | x86 | Fail |
| Emulator `RSR1.210722.013.A2` | 30 | x86_64 | Pass |
| Emulator | 31–37 | x86_64 | Pass, including 16 KiB pages on API 37 |
| Moto G Pure | 31 | armeabi-v7a | Pass |
| 2409FPCC4G | 36 | armeabi-v7a and arm64-v8a | Pass on both |

On API 30, five consecutive runs in each process size reproduced the split.
A separate boot also passed in 64-bit mode. These observations do not
establish the compiler path or predict behavior on other builds.

### Targeted regression results

At `7580456`, each of nine instances ran 11 cases in separate processes per
build variant. These were the initialization diagnostic, all four resource
checks (including `backup_holder_growth`), `arg_float`, `arg_double`,
`long_double_int_args`, `double_return_many_doubles` and both warm-up cases.
Debug passed 99/99 and release passed 94/99. There were no skips.

| Target | Instances | Release per instance | Missed cases |
|---|---:|---:|---|
| API 26 and 27 x86 | 2 | 9/11 | Both warm-up cases |
| API 28 x86 | 1 | 10/11 | `hook_after_jit_warmup` |
| API 31 and 35 x86_64 | 2 | 11/11 | None |
| API 37 x86_64 with 16 KiB pages | 2 | 11/11 | None |
| Moto G Pure API 31 and 2409FPCC4G API 36 | 2 | 11/11 | None |

## Backup

| Test | What it verifies |
|---|---|
| `backup_returns_original_value` | Backup `jmethodID` returned by `Hook()` invokes the original behavior. |
| `backup_call_from_hook_wrap` | Hook function calls backup inline (wrap pattern). |
| `backup_call_from_different_thread` | Backup invoked from a thread other than the one that installed the hook. |
| `backup_loop_1000x` | 1 000 sequential backup invocations, no drift, no leak. |

Opt-in GC gates (`-e only <name>`):

| Test | What it verifies |
|---|---|
| `backup_during_concurrent_gc` | At least 20 000 backup calls while a second thread requests at least 20 GCs. |
| `install_during_concurrent_gc` | Attempts 30 install/unhook transitions, requires at least 10 within 45 seconds while a second thread requests at least 20 GCs. |
| `backup_after_unhook_gc` | At least 10 000 backup calls after unhook while a second thread requests at least 20 GCs. |
| `typed_backup_during_gc` | Attempts 30 `Hooked::invoke()` install/call/unhook cycles, requires at least 10 within 45 seconds while a second thread requests at least 20 GCs. |

## Args

Verifies argument pass-through for every JNI primitive type, plus
object/null/large-string/array shapes.

| Test | What it verifies |
|---|---|
| `arg_boolean`, `arg_byte`, `arg_char`, `arg_short`, `arg_int`, `arg_long`, `arg_float`, `arg_double` | The hook sees the same value the caller passed. `arg_byte` checks signed sign-extension; `arg_long` checks the full 64 bits round-trip. |
| `arg_string_readable_in_hook` | `jstring` arg is a valid local ref inside the hook (`GetStringUTFChars` succeeds). |
| `arg_null_object` | `null` object arg reaches the hook as `nullptr`. |
| `arg_long_string_1mb` | 1 MB string, `GetStringLength` returns 1 048 576. |
| `arg_object_array_mixed_null` | `Object[]` with mixed null entries, array length and per-element nullness preserved. |

## Lifecycle

| Test | What it verifies |
|---|---|
| `hook_uncalled_method` | Target hasn't been invoked yet this session; hook fires on the first call. |
| `hook_after_jit_warmup` | Caller is warmed (50 000 iterations) to encourage JIT compilation, then hook is installed. Compares direct and reflective calls to the same hooked app method, and fails if either misses. A reflective hit alongside a direct miss points to an optimized caller bypassing method dispatch. |
| `warmup_caller_after_hook` | Hook is installed first, then 50 000 warm-up iterations run. Fails if the hook stops firing through tier transitions. |

## Failure

| Test | What it verifies |
|---|---|
| `no_such_class` | `installHook` with a key that points at a bogus class name. Returns non-zero, no crash. |
| `no_such_method` | Method name doesn't exist on a real class. |
| `wrong_signature` | Class+name exist but signature doesn't match, same error code. |
| `null_replacement` | Passing `nullptr` as the replacement → `kInvalidArgument`. |
| `initialize_twice_is_ok` | Second `arthook::Initialize(env)` returns `kOk` (idempotent). |
| `verify_after_initialize` | A later `Initialize(env, true)` reruns the device self-test and returns `kOk`. The test app also uses verified initialization at library load. |
| `hook_before_initialize` | JNI_OnLoad records a Hook call before Initialize; the suite checks it returns `kNotInitialized`. |
| `hook_abstract_method` | Requires `kUnsupportedTarget` rather than a misleading successful install. |

## Resources

| Test | What it verifies |
|---|---|
| `fd_count_stable_after_install_unhook_loop` | Open file descriptors grow by at most four over 25 install/unhook cycles. The count excludes the descriptor opened to enumerate `/proc/self/fd`. |
| `active_hook_count_after_unhook` | The test bridge tracks one additional active hook after installation and returns to baseline after removal. Mapped pages can remain allocated. |
| `rss_growth_bounded_after_loop` | Resident memory grows by less than 8 MiB over ten rounds of 1,000 calls. Smaller leaks can go undetected. |

The instrumentation driver still accepts the older selector
`-e only trampoline_pages_free_after_unhook` for the active hook count check.

`backup_holder_growth` is an opt-in resource gate. It warms the process with
400 install/unhook cycles, then requires RSS growth below 4 MiB over another
400 cycles. RSS includes all resident memory in the process, so this test
alone cannot identify the source of any growth.

## Diagnostics

| Test | What it verifies |
|---|---|
| `print_layout_and_device` | Checks that ArtHook initialized and the process reports a positive page size. Logs the device fingerprint, model, API level, supported ABIs, loaded library ABI, process bitness and page size. |

Pass `-e matrix true` to the instrumentation driver to include an
`ARTHOOK_RESULT` line in the output of `am instrument -w`. This reports
the ABI compiled into the loaded test library, the current process bitness,
the runtime page size in bytes and per-run case counts. A device can support
multiple ABIs, so the first entry in `Build.SUPPORTED_ABIS` can differ from
the library selected for this install.

### Android 17 emulator graphics

On Windows, a fresh Pixel 8 AVD with the 16 KiB image
`system-images;android-37.2;google_apis_ps16k;x86_64` (revision 7,
build `CP41.260831.015`) repeatedly crashed in `surfaceflinger` before the
test app was installed. On an existing AVD, `system_server` also restarted
while saving a task preview after the UI tests finished. Both crash logs
contained `hasReadColorBufferDma` in the Goldfish graphics mapper.

For this specific assertion, add both options when starting a fresh AVD
with `-gpu host` and `-no-snapshot`.

```text
-feature GLDirectMem -feature HasSharedSlotsHostMemoryAllocator
```

With these options, Emulator 37.2.12 and 37.3.10 both booted, ran the
screen recreation test and passed the initialization check on 16 KiB
pages. The process IDs of `surfaceflinger` and `system_server` stayed
stable. On 37.2.12 the assertion recurred with either option alone.

The [Android 17 graphics host](https://android.googlesource.com/platform/hardware/google/gfxstream/+/android-17.0.0_r2/host/render_control.cpp)
advertises color buffer DMA reads only when both features are enabled.
The [guest mapper](https://android.googlesource.com/device/generic/goldfish/+/android-17.0.0_r2/hals/gralloc/mapper.cpp)
requires that capability for non-YUV readback. These emulator options
do not change APK alignment or the ART runtime.

## SKIP semantics

SKIP means the runner could not verify a scenario. The summary counts skips
separately. Headless instrumentation and the device matrix require every
selected case to pass, so any skip makes the run unsuccessful.

1. The scenario can't be re-run in the same process (e.g.
   `static_initializer_interaction` after the first run).
2. The scenario cannot be exercised because a prerequisite is unsupported
   on that runtime (for example, an optional constructor hook).
3. The process could not read a required file descriptor count or VmRSS
   sample, either before or after the measurement loop.
4. A previous case timed out or the driver was interrupted. The runner stops
   scheduling cases because the previous worker may still be running.

SKIPs print their reason on the same line as the result.
An installed hook that misses a call is always a FAIL, even when the cause is
a known ART limitation.

`static_int_add` is a required compatibility check and reports FAIL if the
JNI bridge is missing. Other affected tests SKIP so the report remains useful.

## Adding a new test

1. Pick the category file under
   `app/src/main/java/com/ak4ne/arthooktest/tests/`.
2. Add a `r.add(CAT, "your_test_name", () -> { ... });` block.
3. If the test needs a new target method, add it to
   `Targets.java` and a `Spec` entry to
   `app/src/main/cpp/test_hooks.cpp`.
4. If the replacement needs a new signature, add a `Hook_yourname`
   function to `test_hooks.cpp` and wire it into the Spec entry.

The framework runs cases sequentially on one worker with a 10 s timeout per case
(override via `r.add(CAT, name, timeoutMs, fn)`).
