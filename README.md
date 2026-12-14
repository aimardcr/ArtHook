# ArtHook

A self-contained C++17 static library for hooking Java methods at the ART
(Android Runtime) level. Manipulates `ArtMethod` structures directly via
runtime-derived offsets, **no Frida, no Xposed, no LSPlant, no YAHFA, no
Pine, no SandHook**. Standard system libraries only (`libc`, `libdl`,
`liblog`, and ART symbols resolved at runtime).

ArtHook targets Android 8.0 (API 26) and newer. Compatibility varies with
the ART build, process ABI and calling code. Some release builds miss calls
even after successful initialization. Check the [tested configurations](tests/TESTING.md#app-only-compatibility-results)
and [caveats](#caveats) before relying on a particular device.

## What it does

- Replace a supported Java method's implementation with a C function of matching
  JNI signature.
- Hand back a callable backup for the original method: a `jmethodID` for a
  Java target or a resolved JNI function pointer for a native target.
- Serialize hook installation and removal across threads.
- Discover `ArtMethod` field offsets at initialization without per-version
  offset tables.

## What it does NOT do

- Inject the `.so` into another process. You're expected to have already
  done that (zygisk, ptrace, or whatever else); ArtHook just provides the
  hooking primitive once you're inside.
- Reliably intercept calls already **inlined** into JIT- or AOT-compiled
  callers. Those callers can keep running the inlined copy.
- Provide a scripting layer, argument-logger, or libffi-based generic
  dispatch. Your replacement function must match the original's ABI.

## Build

Requires NDK r25+ and CMake 3.18+.

```sh
cmake -B build/arm64 \
    -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-26 \
    -DCMAKE_BUILD_TYPE=Release
cmake --build build/arm64
```

This produces `build/arm64/libarthook.a`.

Supported ABIs: `arm64-v8a`, `armeabi-v7a`, `x86_64`, `x86`.

For 64-bit Android builds with NDK r25–r27, the `arthook::arthook` CMake
target passes 16 KiB page alignment options to the final link. NDK r28+
provides this alignment by default. An explicit
`ANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=OFF` leaves the choice to the toolchain.
The 32-bit link settings are unchanged.

If you link a standalone `libarthook.a`, configure alignment in your own
build. An archive cannot carry CMake usage requirements. Verify both the
final shared library's load segments and its uncompressed entry in the APK.
See [Android's page size guide](https://developer.android.com/guide/practices/page-sizes)
and the [test app's packaging checks](tests/README.md#checking-native-packaging).

## Consuming from another NDK project

```cmake
add_subdirectory(third_party/arthook)

add_library(my_payload SHARED my_payload.cpp)
target_link_libraries(my_payload PRIVATE arthook::arthook)
```

```cpp
// my_payload.cpp, hooks Object.toString() (a non-native Java method).
#include <arthook/Hooked.h>
#include <android/log.h>

static arthook::Hooked g_toString;

extern "C" JNIEXPORT jstring JNICALL
HookedToString(JNIEnv* env, jobject self) {
    __android_log_print(ANDROID_LOG_INFO, "demo", "toString called");
    return g_toString.invoke<jstring>(env, self);
}

extern "C" JNIEXPORT jint JNICALL
JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (arthook::Initialize(env) != arthook::Status::kOk) return JNI_ERR;

    jclass obj = env->FindClass("java/lang/Object");
    g_toString.install(env, obj, "toString", "()Ljava/lang/String;",
                       reinterpret_cast<void*>(&HookedToString));
    env->DeleteLocalRef(obj);
    return JNI_VERSION_1_6;
}
```

`Hooked::invoke<Ret>(env, thiz, args...)` works the same for native and
non-native targets, instance and static. For static methods pass `nullptr`
as `thiz`, it's ignored. Call `g_toString.release(env)` before the handle
goes out of scope (e.g. from `JNI_OnUnload`); the destructor cannot do it
because no `JNIEnv` is available there.

To stop changing a method's result while other threads still call it, switch
to a typed forwarding callback:

```cpp
extern "C" JNIEXPORT jstring JNICALL
ForwardToString(JNIEnv* env, jobject self) {
    return g_toString.invoke<jstring>(env, self);
}

g_toString.replace(env, reinterpret_cast<void*>(&ForwardToString));
```

`replace()` changes the JNI function without restoring the method's native
dispatch state. Calls already in progress may finish through the previous
function. The hook remains installed and retains its backup and class ref;
call `release(env)` only after callers have quiesced.

The lower-level `arthook::Hook` / `Unhook` API in `ArtHook.h` remains
available if you'd rather manage the backup `jmethodID` and declaring-class
`GlobalRef` yourself.

### Injected payloads (no `JNI_OnLoad`)

If your `.so` is loaded by an injector (zygisk, ptrace, another `.so`
calling `dlopen`) instead of `System.loadLibrary`, there's no `JNI_OnLoad`
callback to hand you a `JavaVM*`. Use `arthook::AttachToJavaVM`, it
locates the running `JavaVM` via `JNI_GetCreatedJavaVMs`, attaches the
calling thread if needed, and detaches automatically on scope exit:

```cpp
#include <arthook/ArtHook.h>
#include <arthook/Hooked.h>

static arthook::Hooked g_toString;

// Called by your injector at some entry point of its choosing.
extern "C" void arthook_payload_start() {
    arthook::AttachToJavaVM([](JNIEnv* env) {
        if (arthook::Initialize(env) != arthook::Status::kOk) return;

        jclass obj = env->FindClass("java/lang/Object");
        g_toString.install(env, obj, "toString", "()Ljava/lang/String;",
                           reinterpret_cast<void*>(&HookedToString));
        env->DeleteLocalRef(obj);
    });
}
```

The hooks installed inside the lambda persist after detach, the
installation is recorded in ART's method tables, not in the env.

## Public API

The full surface is in [`include/arthook/ArtHook.h`](include/arthook/ArtHook.h):

```cpp
namespace arthook {

enum class Status { kOk, kNotInitialized, kLayoutDiscoveryFailed,
                    kMethodNotFound, kTrampolineAllocFailed,
                    kAlreadyHooked, kNotHooked, kInvalidArgument,
                    kOutOfMemory, kNoJniBridge, kDeoptUnavailable,
                    kInternalError, kJitSuspendUnavailable,
                    kSuspendAllUnavailable, kGcCriticalSectionUnavailable,
                    kUnsupportedTarget, kPendingException };

Status Initialize(JNIEnv* env, bool verify = false);  // verify native and Java hooks
Status Hook(JNIEnv* env, jclass clazz, const char* name, const char* sig,
            void* replacement, void** backup_out);
Status HookReflected(JNIEnv* env, jobject reflected_method,
                     void* replacement, void** backup_out);
Status ReplaceHook(JNIEnv* env, jclass clazz, const char* name,
                   const char* sig, void* replacement);
Status RefreshBackup(JNIEnv* env, jclass clazz, const char* name,
                     const char* sig, jmethodID backup);
Status Unhook(JNIEnv* env, jclass clazz, const char* name, const char* sig);

// Set a non-native method's interpreter entry point. May affect future
// entries of a known caller; does not evict compiled or inlined callers.
Status Deoptimize(JNIEnv* env, jclass clazz, const char* name, const char* sig);

bool        IsInitialized();
const char* StatusToString(Status s);

// Also: class-name overloads of Hook/Unhook, the AttachToJavaVM(body) helper,
// and the Hooked RAII wrapper (see the header).
}
```

If a Java exception is already pending, initialization and method management
return `kPendingException` before lookup or modification. The caller retains
the original exception. A rejected removal leaves the existing handle intact.
Empty class names, method names and signatures return `kInvalidArgument`.
See Android's [JNI exception rules](https://developer.android.com/ndk/guides/jni-tips#exceptions).

The replacement function follows the standard JNI calling convention: first
arg `JNIEnv*`, second arg `jobject` (instance) or `jclass` (static), then
the Java parameters mapped to JNI types.

## How layout discovery works

We never hardcode `ArtMethod` offsets per Android version. Instead, at
`Initialize()` time we derive four numbers from the live runtime:

| What                                        | How                                                                                                                                                                                  |
| ------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `sizeof(ArtMethod)`                         | Resolve 6 `java.lang.Object` methods to their underlying `ArtMethod` pointers (JNI IDs may be indices), sort, and take the smallest plausible spacing. |
| `access_flags_` offset                      | The low 16 bits hold standard JVM dex flags. For 4 `public` instance methods of `Object`, those bits can only contain `{kAccPublic, kAccFinal, kAccNative}`. Scan for the unique 32-bit word where every probe satisfies that invariant. |
| `entry_point_from_jni_` & `_quick_compiled_code_` offsets | Structural: the trailing `PtrSizedFields` is `(data_, entry_point_from_quick_compiled_code_)` on every Android with ART since 6.0, so both offsets fall out of `sizeof(ArtMethod)`. |
| `jni_bridge_quick_entry` (= `art_quick_generic_jni_trampoline`) | Required for *non-native* hooks. Sample a fresh instance-native method's quick entry, resolve the libart symbol, locate it in ART's thread quick-entry table, or sample a native `Object` method. If no usable bridge is found, non-native hooks return `kNoJniBridge`. |

If the layout checks fail or return an ambiguous result, `Initialize()`
returns `kLayoutDiscoveryFailed` and the library refuses to install hooks.
Bridge discovery can fail separately while native hooks remain available.
Every initialization probes a fresh Java method through both JNI and a Java
bytecode caller to choose the quick-proxy backend. `Initialize(env, true)`
also checks fresh native and Java probes, their backups, and restoration before
publishing first-time readiness.

The implementation lives in [`src/art/Layout.cpp`](src/art/Layout.cpp) and
is the most safety-critical part of the codebase.

## Architecture

```
include/arthook/ArtHook.h    -- public API (the only header consumers see)
src/
  art/                       -- ArtMethod offset accessors + runtime layout discovery
  elf/                       -- libart.so dynamic + on-disk symbol resolver
  trampoline/                -- per-arch executable trampoline pages + .S templates
  probe/                     -- runtime-built probe dex + InMemoryDexClassLoader injection
  hook/                      -- install/remove hooks; jmethodID ↔ ArtMethod mapping
  util/                      -- Log macros + safe memcpy-based offset reads
```

A hook installation does the following:

1. Resolve target `ArtMethod*` via `GetMethodID` / `FromReflectedMethod`.
2. Snapshot the current access flags + both entry points (used to undo).
3. Allocate a backup ArtMethod and `memcpy` the original into it. Return
   that to the caller as a callable `jmethodID`.
4. For a native target, replace its JNI entry. For a non-native target on a
   runtime that passes the bytecode dispatch probe, keep the target non-native
   and point its quick entry to a class-owned native proxy. The proxy uses the
   generic JNI bridge to call the replacement. Clear `kAccPreCompiled` to
   discourage new JIT callers from inlining the original body; Android 8.0
   and 8.1 can still inline it as described below.
5. If the quick-proxy probe fails, use the earlier method-kind backend for
   ordinary Java methods. It marks the target native and installs the captured
   generic JNI bridge. On ART 14 and newer, copied interface defaults return
   `kUnsupportedTarget` in this case because changing their method kind can
   abort ART's Profile Saver.

`Unhook()` restores the saved access flags and entry points and releases the
declaring-class GlobalRef. The trampoline slot and backup ArtMethod slot are
retained because invocation is lock-free and a thread may still use them.
Trampoline slots are packed into pages where RWX mappings are permitted. If a
device rejects RWX, each slot uses a page written as RW and then changed to RX.
Repeated hook/unhook cycles retain these pages because calls can still be in
flight.

## Threading

Method edits and hook records are serialized. JNI lookup runs outside that
lock because it can initialize a class and execute app code. If another
thread installs the same named hook during lookup, `Hook()` returns
`kAlreadyHooked`. Operations that must resolve a reflected install retry
when hook state changes. `Hook` and `Unhook` also drain ART's JIT compiler
and suspend mutator threads while changing the target's method fields. If
either ART helper is unavailable, the operation returns an error without
changing the target.

The quick-proxy backend keeps the target non-native for the whole hook
lifecycle. Its active-caller `Unhook` stress case passed on both physical
phones in debug and release builds and on selected emulators, including API
26 release and API 33/35/37 debug. If the bytecode dispatch probe rejects the
proxy, ArtHook uses the legacy backend. An in-flight call on that backend can
retain native JNI dispatch after `Unhook` restores the method to Java and
crash ART. Stop new calls and wait for current calls to finish before
`Unhook` on those builds. The stress results do not prove safety on every OEM
runtime or for untested method shapes.

For live result changes, `Hooked::replace()` keeps the native dispatch path
intact. Its opt-in concurrent pass-through gate passed on emulators at every
API level from 26 through 36. The forwarding callback must match the target's
JNI signature and remain loaded while calls can reach it.

Hooked method **invocation** is **lock-free**. The trampoline is a few
bytes of `ldr+br` (ARM64), `ldr+bx` (ARM), `jmp [rip+0]` (x86_64), or
`push+ret` (x86), no synchronization, no extra branches. ART thinks it
called the original method and dispatches normally.

## Caveats

- The [67 app-only checks](tests/TESTING.md#app-only-compatibility-results)
  passed in debug and release on the Android 12 ARM32 and Android 16 ARM64
  phones tested. Release missed calls on emulators at API 26–29 and in
  x86 processes at API 30. On both API 30 images, the same release APK
  passed all 67 checks in x86_64 processes. Some misses occurred on ordinary
  method calls without an explicit warm-up loop.
- **An Android 8.1 x86 release run crashed** in ART's Profile Saver during
  the concurrent installation test. Three retries completed with four
  failed checks each. The crash remains unresolved.
- Concurrent `Unhook` still requires caller quiescence when the quick-proxy
  probe fails. If the runtime's JNI bridge cannot be found, non-native hooks
  can return `kNoJniBridge`.
- A native method that has never been called or bound with `RegisterNatives`
  may still point at ART's lazy JNI lookup stub. That stub is not a callable
  JNI implementation. Requesting a backup for such a method returns
  `kUnsupportedTarget` without changing it. Hook it with `backup_out == nullptr`,
  or let ART resolve it with a normal call before requesting the backup.
- Abstract method slots have no callable body and return `kUnsupportedTarget`.
  Hook the concrete implementation that receives the calls instead.
- On Android 11+ default ART builds `jmethodID` is `(index << 1) | 1` (the
  `kSwapablePointer` JNI-IDs mode), not a direct `ArtMethod*`. We
  transparently round-trip through `env->ToReflectedMethod` and read the
  raw pointer out of the `Executable.artMethod` long field, see
  `src/art/ArtMethod.cpp`.
- AOT-inlined and already-compiled call sites may bypass the hook.
  `kAccCompileDontBother` does not evict existing code. On [Android 8.0](https://android.googlesource.com/platform/art/+/android-8.0.0_r7/compiler/optimizing/inliner.cc)
  and [8.1](https://android.googlesource.com/platform/art/+/android-8.1.0_r31/compiler/optimizing/inliner.cc),
  ART's inliner also omits `return false` after rejecting a non-compilable
  target; [Android 9](https://android.googlesource.com/platform/art/+/android-9.0.0_r61/compiler/optimizing/inliner.cc)
  adds that return. Callers can therefore inline a hooked method even after
  installation on those older ART builds. Hooking before callers go hot reduces
  stale inlines on later ART builds. `Deoptimize` is an opt-in, best-effort
  entry-point change for a known caller. It does not invalidate other compiled
  callers, existing inlined copies, or active compiled frames.
- For interface `default` methods, pass the concrete implementing class to
  `Hook()`. ART can dispatch through a copied method in that class while
  `GetMethodID()` returns the interface's method. ArtHook resolves and checks
  the copied method before patching it, including copies inherited from a
  superclass. A reflected interface method alone does not identify the
  implementing class, so `HookReflected()` returns `kUnsupportedTarget`.
  If the copied method cannot be validated, `Hook()` returns
  `kMethodNotFound`. Unknown ART layouts can still differ; verify on the
  target build.
- [ART's Profile Saver](https://android.googlesource.com/platform/art/+/refs/heads/main/runtime/jit/profile_saver.cc)
  expects copied interface methods to remain non-native. On ART 14 and newer,
  ArtHook keeps the copied class slot non-native and redirects its quick entry
  through a class-owned native proxy. The eight-second
  `long_lived_copied_default` test passes on the Android 12 ARM32 and Android
  16 ARM64 phones and the Android 17 x86_64 emulator. The Android 12 phone
  runs an ART 17 module, so ArtHook reads the active ART generation separately
  from the Android SDK level.
- Some older ART builds interpret Java callers even though JNI calls reach a
  quick entry. The bytecode caller probe detects this and keeps the working
  method-kind backend for those builds. On ART 14 and newer, if the proxy
  cannot pass that probe, copied defaults return `kUnsupportedTarget` instead
  of risking a Profile Saver abort. The Android 12 ARM32 phone with an ART 17
  module passes the proxy probe and the full suite in both debug and release.
- Raw non-native backup IDs refer to class-owned method slots. ART visits
  those slots during moving GC. `RefreshBackup()` remains as a validation API
  for installed hooks; callers no longer need it for GC safety. Backup slots
  remain allocated after unhook so returned IDs stay valid. ArtHook also pins
  each backup's declaring class after unhook; otherwise a backup from a private
  class loader can outlive that class and crash ART during later class
  initialization. It retains one private holder class and class loader for
  every 256 non-native backups created over the process lifetime.

## Test app

A comprehensive test suite lives under [`tests/`](tests), 68 tests across
10 categories (method kinds, modifiers, concurrency, backup, args,
lifecycle, failure, resources, diagnostics, SSL). Open it as an Android
Studio project, run on a device/emulator with API 26+, tap **Run all**.
See [`tests/TESTING.md`](tests/TESTING.md) for what each category covers.
The suite requires its core non-native hook test to run; a missing JNI bridge
is reported as a compatibility failure, not a green run.

The separate [ART runtime controls](tests/README.md#art-runtime-controls)
exercise Java and JNI without initializing ArtHook. Their
[results by OS build, ART module and ABI](tests/TESTING.md#art-runtime-controls)
provide a baseline for comparing devices.

## Examples

[`examples/ssl_bypass/`](examples/ssl_bypass) is a complete payload that
neutralizes the certificate-pinning checks of OkHttp, Trustkit, Conscrypt
`TrustManagerImpl`, WebView, Apache HttpClient, and a handful of legacy
libraries, a port of Maurizio Siddu's `frida_multiple_unpinning` script.
It demonstrates the recommended consumption pattern (deferred init via a
worker thread to avoid the early-startup GC race) and uses the shared
prebuilt `arthook` static lib from [`examples/arthook/`](examples/arthook).
Those prebuilt archives are older snapshots and do not include all fixes in
the current source tree. Example results do not establish compatibility of
the current library, or vice versa.

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md) for build, style, and PR guidelines.

## License

[Apache License 2.0](LICENSE).
