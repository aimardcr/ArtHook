# ArtHook

A self-contained C++17 static library for hooking Java methods at the ART
(Android Runtime) level. Manipulates `ArtMethod` structures directly via
runtime-derived offsets, **no Frida, no Xposed, no LSPlant, no YAHFA, no
Pine, no SandHook**. Standard system libraries only (`libc`, `libdl`,
`liblog`, and ART symbols resolved at runtime).

Designed for Android 8.0 (API 26) and newer without per-version ArtMethod
offset tables. ART internals vary by device build; non-native hooks require a
JNI bridge address and can return `kNoJniBridge` when it cannot be
found. See the test results and limitations below.

## What it does

- Replace a supported Java method's implementation with a C function of matching
  JNI signature.
- Hand back a callable backup for the original method: a `jmethodID` for a
  Java target or a resolved JNI function pointer for a native target.
- Serialize hook installation and removal across threads.
- Survive ART layout changes across Android releases by **discovering**
  `ArtMethod` field offsets at initialization time rather than hardcoding
  them.

## What it does NOT do

- Inject the `.so` into another process. You're expected to have already
  done that (zygisk, ptrace, or whatever else); ArtHook just provides the
  hooking primitive once you're inside.
- Restore methods that have been **inlined** into hot AOT-compiled callers.
  Those callers are not deoptimized, they keep running the inlined copy.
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
                    kSuspendAllUnavailable };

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

// Force a non-native method to the interpreter (deopt a CALLER to defeat
// inlining of a hooked method). Opt-in, best-effort, not sticky.
Status Deoptimize(JNIEnv* env, jclass clazz, const char* name, const char* sig);

bool        IsInitialized();
const char* StatusToString(Status s);

// Also: class-name overloads of Hook/Unhook, the AttachToJavaVM(body) helper,
// and the Hooked RAII wrapper (see the header).
}
```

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
| `jni_bridge_quick_entry` (= `art_quick_generic_jni_trampoline`) | Required for *non-native* hooks. Sample a fresh instance-native method's quick entry, or resolve the libart symbol or a native `Object` method's quick entry. If no usable bridge is found, non-native hooks return `kNoJniBridge`. |

If the layout checks fail or return an ambiguous result, `Initialize()`
returns `kLayoutDiscoveryFailed` and the library refuses to install hooks.
Bridge discovery can fail separately while native hooks remain available.
`Initialize(env, true)` also hooks fresh native and Java probe methods, checks
their backups and restoration, and reports a failed probe before publishing
first-time readiness.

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
4. Rewrite the access flags: set `kAccNative |
   kAccCompileDontBother` while preserving the method's visibility and
   synchronization flags; clear the cluster of dispatch-shortcut bits
   listed in `src/art/AccessFlags.h` (`kAccFastNative`, `kAccCriticalNative`,
   `kAccPreCompiled`, `kAccIntrinsified`, etc.). This forces ART onto the
   generic JNI dispatch path that consults the entry-point fields.
5. Build an RX trampoline pointing at the user's replacement and install
   it as `entry_point_from_jni_`. For *non-native* targets also install
   the captured generic-JNI bridge as `entry_point_from_quick_compiled_code_`
   so quick callers go through it before reaching JNI.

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

For a non-native target, a call already in progress can retain the native JNI
dispatch decision after the method is restored to Java. Repeatedly unhooking
while another thread invoked the target crashed in ART's generic JNI
trampoline on Android 8/12 emulators and both tested ARM phones. The phone
traces include interpreter dispatch, so pausing JIT during the transition is
insufficient. Stop new calls and wait for all current calls to finish before
`Unhook`. Restarting the same warmed caller afterward passed 30 repeated runs
on each emulator and 20 on each phone; this does not establish safety on
unknown ART builds.

For live result changes, `Hooked::replace()` keeps the native dispatch path
intact. Its opt-in concurrent pass-through gate passed on emulators at every
API level from 26 through 36. The forwarding callback must match the target's
JNI signature and remain loaded while calls can reach it.

Hooked method **invocation** is **lock-free**. The trampoline is a few
bytes of `ldr+br` (ARM64), `ldr+bx` (ARM), `jmp [rip+0]` (x86_64), or
`push+ret` (x86), no synchronization, no extra branches. ART thinks it
called the original method and dispatches normally.

## Caveats

- Compatibility is measured per ART build, not guaranteed for every model.
  The current 68-case debug suite passed without skips on emulators at every
  API level from 26 through 37, including an Android 17 x86_64 emulator with
  16 KiB pages. The release suite passed 68/68 on Android 12 ARM32 and Android
  16 ARM64 phones.
  Concurrent `Unhook` remains unsafe as described above. Unknown
  OEM builds may return `kNoJniBridge` for non-native hooks.
- A native method that has never been called or bound with `RegisterNatives`
  may still point at ART's lazy JNI lookup stub. That stub is not a callable
  JNI implementation. Requesting a backup for such a method returns
  `kUnsupportedTarget` without changing it. Hook it with `backup_out == nullptr`,
  or let ART resolve it with a normal call before requesting the backup.
- On Android 11+ default ART builds `jmethodID` is `(index << 1) | 1` (the
  `kSwapablePointer` JNI-IDs mode), not a direct `ArtMethod*`. We
  transparently round-trip through `env->ToReflectedMethod` and read the
  raw pointer out of the `Executable.artMethod` long field, see
  `src/art/ArtMethod.cpp`.
- AOT-inlined and already-compiled call sites may bypass the hook.
  `kAccCompileDontBother` only prevents *future* compilation; it does not
  evict code ART already compiled or inlined, and boot-image
  AOT inlines never fall out. Hook a method before it goes hot. `Deoptimize`
  is an opt-in, best-effort way to force a caller through the interpreter where
  ART exposes the needed entry point.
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
- On Android 12 and older, a debuggable app can force interpreter dispatch for
  a copied default method. The native proxy's quick entry is then bypassed.
  This was observed on the Android 12 ARM32 phone with its ART 17 module;
  release dispatch on the same phone passes the full suite. ART 13 and older
  uses the earlier method-kind path, which passed the debug suite on the API
  26-33 emulators. Avoid copied default hooks on older debuggable apps with a
  newer ART module until interpreter dispatch is supported for the proxy.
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

## Examples

[`examples/ssl_bypass/`](examples/ssl_bypass) is a complete payload that
neutralizes the certificate-pinning checks of OkHttp, Trustkit, Conscrypt
`TrustManagerImpl`, WebView, Apache HttpClient, and a handful of legacy
libraries, a port of Maurizio Siddu's `frida_multiple_unpinning` script.
It demonstrates the recommended consumption pattern (deferred init via a
worker thread to avoid the early-startup GC race) and uses the shared
prebuilt `arthook` static lib from [`examples/arthook/`](examples/arthook).

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md) for build, style, and PR guidelines.

## License

[Apache License 2.0](LICENSE).
