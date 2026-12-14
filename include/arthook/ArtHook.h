// SPDX-License-Identifier: Apache-2.0
//
// ArtHook: ART method hooking. Install/remove takes a mutex; hooked-method
// invocation is lock-free.

#ifndef ARTHOOK_ARTHOOK_H_
#define ARTHOOK_ARTHOOK_H_

#include <jni.h>

namespace arthook {

enum class Status {
    kOk,
    kNotInitialized,
    kLayoutDiscoveryFailed,
    kMethodNotFound,
    kTrampolineAllocFailed,
    kAlreadyHooked,
    kNotHooked,
    kInvalidArgument,   // null/empty argument or other caller misuse
    kOutOfMemory,       // an allocation failed
    kNoJniBridge,       // non-native target but no JNI bridge was captured
    kDeoptUnavailable,  // Deoptimize() can't run: needed libart symbol stripped
    kInternalError,
    kJitSuspendUnavailable,  // ART cannot be quiesced for a method-kind change
    kSuspendAllUnavailable,  // ART mutators cannot be suspended for patching
    kGcCriticalSectionUnavailable,  // ART cannot exclude GC while copying a method
    kUnsupportedTarget,  // the target cannot be safely hooked through this API
};

// Discovers the ArtMethod layout and probes Java bytecode dispatch to select
// a hook backend. Call once per process before any Hook(). Idempotent.
// With `verify`, tests private native and Java methods, their backups, and
// restoration, returning kInternalError if a probe fails. This does not
// verify compiled or inlined callers, which can bypass a hook on some ART
// builds. A first verified initialization is not published until the tests
// pass; later verified calls rerun them.
Status Initialize(JNIEnv* env, bool verify = false);

// Internal: required by the AttachToJavaVM template below. Not public API.
namespace detail {
Status AcquireJniEnv(JNIEnv** env, JavaVM** vm, bool* attached);
}

// Run `body(env)` with a JNIEnv for the calling thread, attaching to the
// JavaVM if needed and detaching on scope exit. Use from libraries not
// loaded via System.loadLibrary (zygisk, ptrace, dlopen).
template <class Fn>
Status AttachToJavaVM(Fn&& body) {
    JNIEnv* env = nullptr;
    JavaVM* vm = nullptr;
    bool attached = false;
    Status s = detail::AcquireJniEnv(&env, &vm, &attached);
    if (s != Status::kOk) return s;
    struct Detacher {
        JNIEnv* env;
        JavaVM* vm;
        bool attached;
        ~Detacher() {
            if (attached && vm) {
                // Detaching with a pending exception can abort under CheckJNI.
                if (env && env->ExceptionCheck()) {
                    env->ExceptionDescribe();
                    env->ExceptionClear();
                }
                vm->DetachCurrentThread();
            }
        }
    } guard{env, vm, attached};
    body(env);
    return Status::kOk;
}

// Replace `name`/`signature` on `clazz` with `replacement` (JNI calling
// convention). `backup_out` receives:
//   - NATIVE target -> callable C fn pointer (original JNI impl). If ART has
//     not yet resolved the native and backup_out is non-null, returns
//     kUnsupportedTarget without installing a hook. A hook without backup
//     can still be installed before native resolution.
//   - NON-NATIVE target -> jmethodID (as void*). Invoke via
//     env->CallNonvirtual*Method(thiz, declaringClass, backup, args...)
//     or CallStatic*Method for static targets. Plain virtual Call*Method
//     re-resolves to the patched target and infinitely recurses.
// Backup storage remains allocated after Unhook(). Non-native backups occupy
// class-owned ArtMethod slots tracked by ART's GC, including after unhook.
// Their declaring classes are also retained for the process lifetime.
Status Hook(JNIEnv* env,
            jclass clazz,
            const char* name,
            const char* signature,
            void* replacement,
            void** backup_out);

// Convenience overload: resolve `class_name` via the app classloader (with
// FindClass fallback) and forward. Accepts JNI ("com/foo/Bar") or dotted
// ("com.foo.Bar") form. Returns kMethodNotFound if the class can't resolve.
Status Hook(JNIEnv* env,
            const char* class_name,
            const char* name,
            const char* signature,
            void* replacement,
            void** backup_out);

// As Hook(), but identifies the target via a java.lang.reflect.Method.
// A reflected interface default method does not carry the concrete class
// whose copied implementation receives virtual calls. Returns
// kUnsupportedTarget for that method; use Hook() with the concrete class.
Status HookReflected(JNIEnv* env, jobject reflected_method, void* replacement, void** backup_out);

// Change only the JNI function of an installed hook. The replacement must
// have the same JNI signature. An invocation already in progress may finish
// through the previous function. This does not restore the ArtMethod kind.
Status ReplaceHook(JNIEnv* env, jclass clazz, const char* name,
                   const char* signature, void* replacement);

// Validate that a raw backup belongs to the installed hook. Kept for source
// compatibility; GC refresh is no longer needed because ART tracks backups.
// Returns kNotHooked after the hook is removed.
Status RefreshBackup(JNIEnv* env, jclass clazz, const char* name,
                     const char* signature, jmethodID backup);

// Force a NON-NATIVE method to run in the interpreter so already-compiled or
// inlined callers re-dispatch through it. Opt-in mitigation for the AOT/JIT
// inline gap: to make a hooked method fire from a caller that inlined it,
// Deoptimize the CALLER (the hooked method itself is refused with
// kAlreadyHooked). Best-effort and not sticky; returns kDeoptUnavailable when
// the needed libart symbol is stripped.
Status Deoptimize(JNIEnv* env, jclass clazz, const char* name, const char* signature);

// Restore the original. Backup storage remains valid. On ART builds where the
// quick-proxy backend is unavailable, a non-native in-flight call may retain
// the JNI path after restoration and crash. Quiesce callers before unhooking
// on those builds; see README.md's Threading section.
Status Unhook(JNIEnv* env, jclass clazz, const char* name, const char* signature);
Status Unhook(JNIEnv* env, const char* class_name, const char* name, const char* signature);

bool IsInitialized();
const char* StatusToString(Status s);

}  // namespace arthook

#endif  // ARTHOOK_ARTHOOK_H_
