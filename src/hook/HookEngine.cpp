// SPDX-License-Identifier: Apache-2.0
//
// HookEngine: install/remove ArtMethod-level hooks.
//
// Threading: install/remove take g_mutex; invocation is lock-free (entry
// writes are word-sized and aligned). Because invocation is lock-free,
// Unhook leaks the trampoline page rather than risk freeing one a thread is
// still executing.

#include "hook/HookEngine.h"

#include <jni.h>
#include <sys/system_properties.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <unordered_map>

#include "art/AccessFlags.h"
#include "art/ArtMethod.h"
#include "art/Layout.h"
#include "elf/ElfResolver.h"
#include "hook/SelfTest.h"
#include "jvm/ClassLookup.h"
#include "trampoline/Trampoline.h"
#include "util/Log.h"

namespace arthook {

namespace {

struct HookEntry {
    ArtMethodPtr target = nullptr;
    void* backup_storage = nullptr;
    uint32_t original_flags = 0;
    void* original_quick_entry = nullptr;
    void* original_jni_entry = nullptr;
    TrampolinePage trampoline = {};
    jclass declaring_class_ref = nullptr;  // GlobalRef pinning the class
};

// Initializers are serialized separately because the self-test calls Hook
// and Unhook, which take g_mutex. Only the self-test thread may use those
// operations before initialization is published to other threads.
std::atomic<bool> g_initialized{false};
std::mutex g_init_mutex;
thread_local bool g_self_test_active = false;
std::mutex g_mutex;
std::unordered_map<ArtMethodPtr, HookEntry> g_hooks;

bool ReadyForHook() {
    return g_initialized.load() || g_self_test_active;
}

// ART's ScopedJitSuspend drains queued and active compilations before a
// method changes between Java and native. Without it, JitCodeCache::Commit
// can interpret an in-flight Java compilation as a JNI-stub compilation.
class ScopedJitSuspend {
public:
    ScopedJitSuspend() {
        static auto ctor = reinterpret_cast<void (*)(void*)>(
            ResolveLibartSymbol("_ZN3art3jit16ScopedJitSuspendC1Ev"));
        static auto dtor = reinterpret_cast<void (*)(void*)>(
            ResolveLibartSymbol("_ZN3art3jit16ScopedJitSuspendD1Ev"));
        dtor_ = dtor;
        if (ctor && dtor_) {
            ctor(storage_);
            active_ = true;
        }
    }
    ~ScopedJitSuspend() {
        if (active_) dtor_(storage_);
    }
    bool active() const { return active_; }
    ScopedJitSuspend(const ScopedJitSuspend&) = delete;
    ScopedJitSuspend& operator=(const ScopedJitSuspend&) = delete;

private:
    alignas(16) unsigned char storage_[64] = {};
    void (*dtor_)(void*) = nullptr;
    bool active_ = false;
};

// Mutator threads must see a complete ArtMethod transition. ART's helper
// suspends them and takes the exclusive mutator lock for the patch window.
// Call only from a JNI native thread, with no JNI operations inside the scope.
class ScopedSuspendAll {
public:
    ScopedSuspendAll() {
        static auto ctor = reinterpret_cast<void (*)(void*, const char*, bool)>(
            ResolveLibartSymbol("_ZN3art16ScopedSuspendAllC1EPKcb"));
        static auto dtor = reinterpret_cast<void (*)(void*)>(
            ResolveLibartSymbol("_ZN3art16ScopedSuspendAllD1Ev"));
        dtor_ = dtor;
        if (ctor && dtor_) {
            ctor(storage_, "ArtHook method transition", false);
            active_ = true;
        }
    }
    ~ScopedSuspendAll() {
        if (active_) dtor_(storage_);
    }
    bool active() const { return active_; }
    ScopedSuspendAll(const ScopedSuspendAll&) = delete;
    ScopedSuspendAll& operator=(const ScopedSuspendAll&) = delete;

private:
    alignas(16) unsigned char storage_[64] = {};
    void (*dtor_)(void*) = nullptr;
    bool active_ = false;
};

int DeviceApiLevel() {
    static const int level = [] {
        char value[PROP_VALUE_MAX] = {};
        if (__system_property_get("ro.build.version.sdk", value) <= 0) return 0;
        return std::atoi(value);
    }();
    return level;
}

void* AllocateArtMethodSlot() {
    void* p = nullptr;
    if (posix_memalign(&p, 16, Layout().art_method_size) != 0) return nullptr;
    return p;
}

void FreeArtMethodSlot(void* p) {
    std::free(p);
}

// Install a hook on `target`. Caller holds g_mutex. `declaring` (may be null)
// is pinned via a GlobalRef so its LinearAlloc (holding `target`) survives
// the hook. backup_out gets the native fn pointer, or the backup ArtMethod as
// a jmethodID for non-native targets.
Status InstallHookLocked(
    JNIEnv* env, jclass declaring, ArtMethodPtr target, void* replacement, void** backup_out) {
    if (g_hooks.find(target) != g_hooks.end()) return Status::kAlreadyHooked;

    ScopedJitSuspend jit_pause;
    if (!jit_pause.active()) return Status::kJitSuspendUnavailable;

    HookEntry e;
    e.target = target;
    const int api_level = DeviceApiLevel();
    const uint32_t dont_compile =
        api_level == 26 ? kAccCompileDontBotherOreo : kAccCompileDontBother;
    // Allocate and pin before taking the exclusive mutator lock. JNI calls and
    // page allocation must not run while all Java threads are suspended.
    e.backup_storage = AllocateArtMethodSlot();
    if (!e.backup_storage) return Status::kOutOfMemory;

    e.trampoline = BuildTrampoline(replacement);
    if (!e.trampoline.entry) {
        FreeArtMethodSlot(e.backup_storage);
        return Status::kTrampolineAllocFailed;
    }
    if (env && declaring) {
        e.declaring_class_ref = static_cast<jclass>(env->NewGlobalRef(declaring));
        if (!e.declaring_class_ref) {
            FreeTrampoline(e.trampoline);
            FreeArtMethodSlot(e.backup_storage);
            return Status::kOutOfMemory;
        }
    }

    bool was_native = false;
    Status transition = Status::kOk;
    {
        ScopedSuspendAll mutator_pause;
        if (!mutator_pause.active()) {
            transition = Status::kSuspendAllUnavailable;
        } else {
            e.original_flags = GetAccessFlags(target);
            e.original_quick_entry = GetEntryPointFromQuickCompiledCode(target);
            e.original_jni_entry = GetEntryPointFromJni(target);
            was_native = (e.original_flags & kAccNative) != 0;
            if (!was_native && !Layout().jni_bridge_quick_entry) {
                transition = Status::kNoJniBridge;
            } else {
                if (!was_native) {
                    CopyArtMethod(e.backup_storage, target);
                    // The off-heap copy must not be scheduled for JIT compilation.
                    SetAccessFlags(e.backup_storage, e.original_flags | dont_compile);
                }
                uint32_t flags = e.original_flags & ~kAccHookClearMask;
                // Android 10-12 caches interpreter dispatch here. Android 13
                // repurposed the bit, so only clear it on older ART.
                if (api_level > 0 && api_level <= 32) flags &= ~kAccFastInterpreterInvoke;
                flags |= kAccNative | dont_compile;

                SetEntryPointFromJni(target, e.trampoline.entry);
                if (!was_native) {
                    SetEntryPointFromQuickCompiledCode(target, Layout().jni_bridge_quick_entry);
                }
                SetAccessFlags(target, flags);
            }
        }
    }
    if (transition != Status::kOk) {
        if (e.declaring_class_ref) env->DeleteGlobalRef(e.declaring_class_ref);
        FreeTrampoline(e.trampoline);
        FreeArtMethodSlot(e.backup_storage);
        return transition;
    }
    if (was_native) {
        FreeArtMethodSlot(e.backup_storage);
        e.backup_storage = nullptr;
    }

    if (backup_out) {
        // Native: the original JNI fn pointer. Non-native: the backup
        // ArtMethod as a jmethodID (for env->CallNonvirtual*Method).
        *backup_out = was_native ? e.original_jni_entry : ArtMethodToMethodId(e.backup_storage);
    }

    g_hooks.emplace(target, std::move(e));
    return Status::kOk;
}

// Resolve the declaring class of a reflected Method/Constructor as a local
// ref (caller deletes), nullptr on failure with exceptions cleared.
jclass DeclaringClassOfReflected(JNIEnv* env, jobject reflected) {
    jclass mcls = env->GetObjectClass(reflected);
    if (!mcls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return nullptr;
    }
    jmethodID m = env->GetMethodID(mcls, "getDeclaringClass", "()Ljava/lang/Class;");
    env->DeleteLocalRef(mcls);
    if (!m) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return nullptr;
    }
    jobject cls = env->CallObjectMethod(reflected, m);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    return static_cast<jclass>(cls);
}

}  // namespace

Status HookEngine::Initialize(JNIEnv* env, bool verify) {
    if (!env) return Status::kInvalidArgument;
    std::lock_guard<std::mutex> init_lk(g_init_mutex);
    if (!g_initialized) {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (!DiscoverLayout(env)) return Status::kLayoutDiscoveryFailed;
    }
    // Run every requested verification, including one requested after an
    // earlier unverified Initialize(). Do not publish a first initialization
    // until the test passes. The test itself uses Hook/Unhook on this thread.
    if (verify) {
        g_self_test_active = true;
        bool passed = RunSelfTest(env);
        g_self_test_active = false;
        if (!passed) {
            LOGE("HookEngine: self-test failed; hooking may not work on this device");
            return Status::kInternalError;
        }
    }
    if (!g_initialized) {
        g_initialized = true;
        LOGI("HookEngine initialized");
    }
    return Status::kOk;
}

bool HookEngine::IsInitialized() {
    return g_initialized.load();
}

Status HookEngine::Hook(JNIEnv* env,
                        jclass clazz,
                        const char* name,
                        const char* signature,
                        void* replacement,
                        void** backup_out) {
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!env || !clazz || !name || !signature || !replacement) {
        return Status::kInvalidArgument;
    }
    ArtMethodPtr target = ArtMethodFromJniBinding(env, clazz, name, signature);
    if (!target) return Status::kMethodNotFound;

    std::lock_guard<std::mutex> lk(g_mutex);
    Status s = InstallHookLocked(env, clazz, target, replacement, backup_out);
    if (s == Status::kOk) {
        LOGI("Hooked %s%s (target=%p replacement=%p backup=%p)",
             name,
             signature,
             target,
             replacement,
             backup_out ? *backup_out : nullptr);
    }
    return s;
}

Status HookEngine::HookReflected(JNIEnv* env,
                                 jobject reflected,
                                 void* replacement,
                                 void** backup_out) {
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!env || !reflected || !replacement) return Status::kInvalidArgument;
    ArtMethodPtr target = ArtMethodFromReflected(env, reflected);
    if (!target) return Status::kMethodNotFound;

    // The method's storage belongs to its declaring class. Do not install a
    // hook if we cannot keep that class alive.
    jclass declaring = DeclaringClassOfReflected(env, reflected);
    if (!declaring) return Status::kMethodNotFound;

    std::lock_guard<std::mutex> lk(g_mutex);
    Status s = InstallHookLocked(env, declaring, target, replacement, backup_out);
    if (declaring) env->DeleteLocalRef(declaring);
    if (s == Status::kOk) {
        LOGI("Hooked reflected method (target=%p backup=%p)",
             target,
             backup_out ? *backup_out : nullptr);
    }
    return s;
}

Status HookEngine::ReplaceHook(JNIEnv* env, jclass clazz, const char* name,
                                const char* signature, void* replacement) {
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!env || !clazz || !name || !signature || !replacement) return Status::kInvalidArgument;
    ArtMethodPtr target = ArtMethodFromJniBinding(env, clazz, name, signature);
    if (!target) return Status::kMethodNotFound;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (g_hooks.find(target) == g_hooks.end()) return Status::kNotHooked;
    SetEntryPointFromJni(target, replacement);
    return Status::kOk;
}

Status RefreshBackup(JNIEnv* env, jclass clazz, const char* name,
                     const char* signature, jmethodID backup) {
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!env || !clazz || !name || !signature || !backup) return Status::kInvalidArgument;
    ArtMethodPtr target = ArtMethodFromJniBinding(env, clazz, name, signature);
    if (!target) return Status::kMethodNotFound;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_hooks.find(target);
    if (it == g_hooks.end()) return Status::kNotHooked;
    if (ArtMethodToMethodId(it->second.backup_storage) != backup) {
        return Status::kInvalidArgument;
    }
    detail::RefreshBackupClass(it->second.backup_storage, target);
    return Status::kOk;
}

Status HookEngine::Unhook(JNIEnv* env, jclass clazz, const char* name, const char* signature) {
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!env || !clazz || !name || !signature) return Status::kInvalidArgument;
    ArtMethodPtr target = ArtMethodFromJniBinding(env, clazz, name, signature);
    if (!target) return Status::kMethodNotFound;

    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_hooks.find(target);
    if (it == g_hooks.end()) return Status::kNotHooked;

    ScopedJitSuspend jit_pause;
    if (!jit_pause.active()) return Status::kJitSuspendUnavailable;

    HookEntry& e = it->second;
    {
        ScopedSuspendAll mutator_pause;
        if (!mutator_pause.active()) return Status::kSuspendAllUnavailable;
        SetEntryPointFromQuickCompiledCode(target, e.original_quick_entry);
        SetEntryPointFromJni(target, e.original_jni_entry);
        SetAccessFlags(target, e.original_flags);
    }

    // Retain the backup slot and pooled trampoline slot: invocation is
    // lock-free, so a thread may still use either after the transition.
    // Repeated hook/unhook cycles consume more slots and eventually pages.
    if (e.declaring_class_ref) env->DeleteGlobalRef(e.declaring_class_ref);

    g_hooks.erase(it);
    LOGI("Unhooked %s%s (target=%p)", name, signature, target);
    return Status::kOk;
}

// ---- Public API forwarders -------------------------------------------------

Status Initialize(JNIEnv* env, bool verify) {
    return HookEngine::Initialize(env, verify);
}
bool IsInitialized() {
    return HookEngine::IsInitialized();
}

Status Hook(JNIEnv* env,
            jclass clazz,
            const char* name,
            const char* signature,
            void* replacement,
            void** backup_out) {
    return HookEngine::Hook(env, clazz, name, signature, replacement, backup_out);
}

Status Hook(JNIEnv* env,
            const char* class_name,
            const char* name,
            const char* signature,
            void* replacement,
            void** backup_out) {
    if (!env || !class_name) return Status::kInvalidArgument;
    jclass clazz = FindClassByName(env, class_name);
    if (!clazz) return Status::kMethodNotFound;
    Status s = HookEngine::Hook(env, clazz, name, signature, replacement, backup_out);
    env->DeleteLocalRef(clazz);
    return s;
}

Status HookReflected(JNIEnv* env, jobject reflected_method, void* replacement, void** backup_out) {
    return HookEngine::HookReflected(env, reflected_method, replacement, backup_out);
}
Status ReplaceHook(JNIEnv* env, jclass clazz, const char* name,
                   const char* signature, void* replacement) {
    return HookEngine::ReplaceHook(env, clazz, name, signature, replacement);
}

Status Unhook(JNIEnv* env, jclass clazz, const char* name, const char* signature) {
    return HookEngine::Unhook(env, clazz, name, signature);
}

Status Unhook(JNIEnv* env, const char* class_name, const char* name, const char* signature) {
    if (!env || !class_name) return Status::kInvalidArgument;
    jclass clazz = FindClassByName(env, class_name);
    if (!clazz) return Status::kMethodNotFound;
    Status s = HookEngine::Unhook(env, clazz, name, signature);
    env->DeleteLocalRef(clazz);
    return s;
}

bool IsTargetHooked(void* target) {
    if (!target) return false;
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_hooks.find(target) != g_hooks.end();
}

const char* StatusToString(Status s) {
    switch (s) {
        case Status::kOk:
            return "kOk";
        case Status::kNotInitialized:
            return "kNotInitialized";
        case Status::kLayoutDiscoveryFailed:
            return "kLayoutDiscoveryFailed";
        case Status::kMethodNotFound:
            return "kMethodNotFound";
        case Status::kTrampolineAllocFailed:
            return "kTrampolineAllocFailed";
        case Status::kAlreadyHooked:
            return "kAlreadyHooked";
        case Status::kNotHooked:
            return "kNotHooked";
        case Status::kInvalidArgument:
            return "kInvalidArgument";
        case Status::kOutOfMemory:
            return "kOutOfMemory";
        case Status::kNoJniBridge:
            return "kNoJniBridge";
        case Status::kDeoptUnavailable:
            return "kDeoptUnavailable";
        case Status::kInternalError:
            return "kInternalError";
        case Status::kJitSuspendUnavailable:
            return "kJitSuspendUnavailable";
        case Status::kSuspendAllUnavailable:
            return "kSuspendAllUnavailable";
    }
    return "<unknown>";
}

}  // namespace arthook
