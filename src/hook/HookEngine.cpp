// SPDX-License-Identifier: Apache-2.0

#include "hook/HookEngine.h"

#include <jni.h>
#include <sys/system_properties.h>

#include <atomic>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "art/AccessFlags.h"
#include "art/ArtMethod.h"
#include "art/Layout.h"
#include "elf/ElfResolver.h"
#include "hook/SelfTest.h"
#include "jvm/ClassLookup.h"
#include "probe/Probe.h"
#include "trampoline/Trampoline.h"
#include "util/Log.h"

namespace arthook {

namespace {

struct HookEntry {
    ArtMethodPtr target = nullptr;
    void* backup_storage = nullptr;
    void* quick_proxy = nullptr;
    uint32_t original_flags = 0;
    void* original_quick_entry = nullptr;
    void* original_jni_entry = nullptr;
    TrampolinePage trampoline = {};
    TrampolinePage quick_redirect = {};
    jclass declaring_class_ref = nullptr;
    std::string name;
    std::string signature;
};

struct BackupPool {
    jclass holder_ref = nullptr;
    std::vector<ArtMethodPtr> slots;
    unsigned next = 0;
};

std::atomic<bool> g_initialized{false};
std::mutex g_init_mutex;
thread_local bool g_self_test_active = false;
thread_local bool g_proxy_probe_active = false;
std::atomic<bool> g_proxy_probe_complete{false};
std::atomic<bool> g_proxy_supported{false};
std::mutex g_mutex;
uint64_t g_generation = 0;
std::unordered_map<ArtMethodPtr, HookEntry> g_hooks;
std::vector<BackupPool> g_backup_pools;
std::array<ArtMethodPtr, 2> g_unused_backup_slots{};
unsigned g_unused_backup_count = 0;
std::vector<jclass> g_retained_backup_classes;

auto FindNamedHookLocked(JNIEnv* env, jclass clazz, const char* name, const char* signature)
    -> decltype(g_hooks.begin()) {
    for (auto it = g_hooks.begin(); it != g_hooks.end(); ++it) {
        const HookEntry& entry = it->second;
        if (entry.name == name && entry.signature == signature &&
            entry.declaring_class_ref && env->IsSameObject(clazz, entry.declaring_class_ref)) {
            return it;
        }
    }
    return g_hooks.end();
}

ArtMethodPtr ResolveInstalledTarget(JNIEnv* env, jclass clazz, const char* name,
                                    const char* signature) {
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        auto it = FindNamedHookLocked(env, clazz, name, signature);
        if (it != g_hooks.end()) return it->first;
    }
    return ArtMethodFromJniBinding(env, clazz, name, signature);
}

ArtMethodPtr AllocateTrackedBackup(JNIEnv* env) {
    if (g_unused_backup_count != 0) {
        return g_unused_backup_slots[--g_unused_backup_count];
    }
    if (g_backup_pools.empty() ||
        g_backup_pools.back().next == Probe::kBackupPoolSize) {
        jclass holder = Probe::LoadBackupPoolClass(env);
        if (!holder) return nullptr;
        jclass ref = static_cast<jclass>(env->NewGlobalRef(holder));
        env->DeleteLocalRef(holder);
        if (!ref) return nullptr;
        BackupPool pool;
        pool.holder_ref = ref;
        pool.slots.reserve(Probe::kBackupPoolSize);
        for (unsigned i = 0; i < Probe::kBackupPoolSize; ++i) {
            char name[6];
            Probe::BackupPoolMethodName(i, name);
            ArtMethodPtr slot = ArtMethodFromJniBinding(env, ref, name, "()V");
            if (!slot) {
                env->DeleteGlobalRef(ref);
                return nullptr;
            }
            pool.slots.push_back(slot);
        }
        g_backup_pools.push_back(std::move(pool));
    }
    BackupPool& pool = g_backup_pools.back();
    return pool.slots[pool.next++];
}

class ScopedBackupReservations {
public:
    explicit ScopedBackupReservations(HookEntry* entry) : entry_(entry) {}
    ~ScopedBackupReservations() {
        if (committed_) return;
        if (entry_->quick_proxy) {
            g_unused_backup_slots[g_unused_backup_count++] = entry_->quick_proxy;
        }
        if (entry_->backup_storage) {
            g_unused_backup_slots[g_unused_backup_count++] = entry_->backup_storage;
        }
    }
    void Commit() { committed_ = true; }
    ScopedBackupReservations(const ScopedBackupReservations&) = delete;
    ScopedBackupReservations& operator=(const ScopedBackupReservations&) = delete;

private:
    HookEntry* entry_;
    bool committed_ = false;
};

bool ReadyForHook() {
    return g_initialized.load() || g_self_test_active;
}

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

void** BionicTls() {
    void** tls = nullptr;
#if defined(__aarch64__)
    __asm__("mrs %0, tpidr_el0" : "=r"(tls));
#elif defined(__arm__)
    __asm__("mrc p15, 0, %0, c13, c0, 3" : "=r"(tls));
#elif defined(__i386__)
    __asm__("movl %%gs:0, %0" : "=r"(tls));
#elif defined(__x86_64__)
    __asm__("mov %%fs:0, %0" : "=r"(tls));
#endif
    return tls;
}

class ScopedGCCriticalSection {
public:
    explicit ScopedGCCriticalSection(bool required) {
        if (!required) return;
        static auto ctor = reinterpret_cast<void (*)(void*, void*, int, int)>(
            ResolveLibartSymbol("_ZN3art2gc23ScopedGCCriticalSectionC1EPNS_6ThreadENS0_7GcCauseENS0_13CollectorTypeE"));
        if (!ctor) {
            ctor = reinterpret_cast<void (*)(void*, void*, int, int)>(
                ResolveLibartSymbol("_ZN3art2gc23ScopedGCCriticalSectionC2EPNS_6ThreadENS0_7GcCauseENS0_13CollectorTypeE"));
        }
        static auto dtor = reinterpret_cast<void (*)(void*)>(
            ResolveLibartSymbol("_ZN3art2gc23ScopedGCCriticalSectionD1Ev"));
        if (!dtor) {
            dtor = reinterpret_cast<void (*)(void*)>(
                ResolveLibartSymbol("_ZN3art2gc23ScopedGCCriticalSectionD2Ev"));
        }
        if (!ctor || !dtor) {
            LOGE("GC guard unavailable: ctor=%p dtor=%p", reinterpret_cast<void*>(ctor),
                 reinterpret_cast<void*>(dtor));
            return;
        }
        void** tls = BionicTls();
        void* self = tls ? tls[7] : nullptr;
        if (!self) {
            LOGE("GC guard unavailable: current ART thread is null");
            return;
        }
        dtor_ = dtor;
        ctor(storage_, self, 10, 10);
        active_ = true;
    }
    ~ScopedGCCriticalSection() {
        if (active_) dtor_(storage_);
    }
    bool active() const { return active_; }
    ScopedGCCriticalSection(const ScopedGCCriticalSection&) = delete;
    ScopedGCCriticalSection& operator=(const ScopedGCCriticalSection&) = delete;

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

Status InstallHookLocked(
    JNIEnv* env, jclass declaring, const char* name, const char* signature,
    ArtMethodPtr target, void* replacement, void** backup_out) {
    if (g_hooks.find(target) != g_hooks.end()) return Status::kAlreadyHooked;
    if (GetAccessFlags(target) & kAccAbstract) return Status::kUnsupportedTarget;

    ScopedJitSuspend jit_pause;
    if (!jit_pause.active()) return Status::kJitSuspendUnavailable;

    HookEntry e;
    ScopedBackupReservations backup_reservations(&e);
    e.target = target;
    if (name) e.name = name;
    if (signature) e.signature = signature;
    const int api_level = DeviceApiLevel();
    const int art_generation = ArtRuntimeGeneration();
    const uint32_t dont_compile =
        api_level == 26 ? kAccCompileDontBotherOreo : kAccCompileDontBother;
    static void* const lookup_stub = ResolveLibartSymbol("art_jni_dlsym_lookup_stub");
    static void* const critical_lookup_stub =
        ResolveLibartSymbol("art_jni_dlsym_lookup_critical_stub");
    const bool needs_backup = (GetAccessFlags(target) & kAccNative) == 0;
    const bool copied_default = (GetAccessFlags(target) & kAccDefault) != 0;
    const bool use_quick_proxy = needs_backup &&
                                 (g_proxy_probe_active || g_proxy_supported.load());
    if (needs_backup && copied_default && art_generation >= 34 && !use_quick_proxy)
        return Status::kUnsupportedTarget;
    if (needs_backup) {
        e.backup_storage = AllocateTrackedBackup(env);
        if (!e.backup_storage) return Status::kOutOfMemory;
        if (use_quick_proxy) {
            e.quick_proxy = AllocateTrackedBackup(env);
            if (!e.quick_proxy) return Status::kOutOfMemory;
        }
    }

    e.trampoline = BuildTrampoline(replacement);
    if (!e.trampoline.entry) {
        return Status::kTrampolineAllocFailed;
    }
    if (e.quick_proxy) {
        e.quick_redirect = BuildMethodRedirect(e.quick_proxy,
                                                Layout().offset_entry_point_quick_code);
        if (!e.quick_redirect.entry) return Status::kTrampolineAllocFailed;
    }
    if (env && declaring) {
        e.declaring_class_ref = static_cast<jclass>(env->NewGlobalRef(declaring));
        if (!e.declaring_class_ref) {
            FreeTrampoline(e.trampoline);
            return Status::kOutOfMemory;
        }
    }

    bool was_native = false;
    Status transition = Status::kOk;
    {
        ScopedGCCriticalSection gc_guard(needs_backup);
        if (needs_backup && !gc_guard.active()) {
            if (e.declaring_class_ref) env->DeleteGlobalRef(e.declaring_class_ref);
            FreeTrampoline(e.trampoline);
            return Status::kGcCriticalSectionUnavailable;
        }
        ScopedSuspendAll mutator_pause;
        if (!mutator_pause.active()) {
            transition = Status::kSuspendAllUnavailable;
        } else {
            e.original_flags = GetAccessFlags(target);
            e.original_quick_entry = GetEntryPointFromQuickCompiledCode(target);
            e.original_jni_entry = GetEntryPointFromJni(target);
            was_native = (e.original_flags & kAccNative) != 0;
            if (was_native == needs_backup) {
                transition = Status::kInternalError;
            } else if (was_native && backup_out &&
                       ((!Layout().jni_lookup_stub && !lookup_stub) ||
                        !e.original_jni_entry ||
                        e.original_jni_entry == Layout().jni_lookup_stub ||
                        (lookup_stub && e.original_jni_entry == lookup_stub) ||
                        (critical_lookup_stub && e.original_jni_entry == critical_lookup_stub))) {
                transition = Status::kUnsupportedTarget;
            } else if (!was_native && !Layout().jni_bridge_quick_entry) {
                transition = Status::kNoJniBridge;
            } else {
                if (!was_native) {
                    CopyArtMethod(e.backup_storage, target);
                    SetAccessFlags(e.backup_storage, e.original_flags | dont_compile);
                }
                if (e.quick_proxy) {
                    CopyArtMethod(e.quick_proxy, target);
                    uint32_t proxy_flags = (e.original_flags & 0xffffu) |
                                           (e.original_flags & kAccDeclaredSynchronized);
                    proxy_flags &= ~(kAccAbstract | kAccInterface);
                    SetAccessFlags(e.quick_proxy, proxy_flags | kAccNative | dont_compile);
                    SetEntryPointFromJni(e.quick_proxy, e.trampoline.entry);
                    SetEntryPointFromQuickCompiledCode(e.quick_proxy,
                                                       Layout().jni_bridge_quick_entry);
                    SetEntryPointFromQuickCompiledCode(target, e.quick_redirect.entry);
                    SetAccessFlags(target, (e.original_flags & ~kAccPreCompiled) |
                                               dont_compile);
                } else {
                    uint32_t flags = e.original_flags & ~kAccHookClearMask;
                    if (art_generation > 0 && art_generation <= 32)
                        flags &= ~kAccFastInterpreterInvoke;
                    flags |= kAccNative | dont_compile;

                    SetEntryPointFromJni(target, e.trampoline.entry);
                    if (!was_native) {
                        SetEntryPointFromQuickCompiledCode(target, Layout().jni_bridge_quick_entry);
                    }
                    SetAccessFlags(target, flags);
                }
            }
        }
    }
    if (transition != Status::kOk) {
        if (e.declaring_class_ref) env->DeleteGlobalRef(e.declaring_class_ref);
        FreeTrampoline(e.trampoline);
        return transition;
    }

    if (backup_out) {
        *backup_out = was_native ? e.original_jni_entry : ArtMethodToMethodId(e.backup_storage);
    }

    g_hooks.emplace(target, std::move(e));
    backup_reservations.Commit();
    ++g_generation;
    return Status::kOk;
}

Status UnhookEntryLocked(JNIEnv* env, decltype(g_hooks.begin()) it,
                         const char* name, const char* signature) {
    ArtMethodPtr target = it->first;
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

    if (e.declaring_class_ref) {
        if (e.backup_storage) {
            g_retained_backup_classes.push_back(e.declaring_class_ref);
        } else {
            env->DeleteGlobalRef(e.declaring_class_ref);
        }
    }
    g_hooks.erase(it);
    ++g_generation;
    LOGI("Unhooked %s%s (target=%p)", name, signature, target);
    return Status::kOk;
}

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

}

uint64_t LifecycleGeneration() {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_generation;
}

Status DeoptimizeIfUnchanged(uint64_t generation, void* target,
                             Status (*deoptimize)(void*), bool* retry) {
    std::lock_guard<std::mutex> lk(g_mutex);
    *retry = g_generation != generation;
    if (*retry) return Status::kOk;
    if (!target) return Status::kMethodNotFound;
    if (g_hooks.find(target) != g_hooks.end()) return Status::kAlreadyHooked;
    Status status = deoptimize(target);
    if (status == Status::kOk) ++g_generation;
    return status;
}

Status HookEngine::Initialize(JNIEnv* env, bool verify) {
    if (auto s = CheckJniEntry(env); s != Status::kOk) return s;
    std::lock_guard<std::mutex> init_lk(g_init_mutex);
    if (!g_initialized) {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (!DiscoverLayout(env)) return Status::kLayoutDiscoveryFailed;
    }
    if (!g_proxy_probe_complete.load()) {
        const bool prior_self_test = g_self_test_active;
        g_self_test_active = true;
        g_proxy_probe_active = true;
        const bool supported = RunJavaDispatchSelfTest(env);
        g_proxy_probe_active = false;
        g_self_test_active = prior_self_test;
        LOGI("quick proxy dispatch %s on this ART process",
             supported ? "verified" : "unavailable");
        g_proxy_supported = supported;
        g_proxy_probe_complete = true;
    }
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
                        void** backup_out,
                        uint32_t* original_flags_out) {
    if (auto s = CheckMethodRequest(env, name, signature); s != Status::kOk) return s;
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!clazz || !replacement) return Status::kInvalidArgument;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (FindNamedHookLocked(env, clazz, name, signature) != g_hooks.end()) {
            return Status::kAlreadyHooked;
        }
    }
    ArtMethodPtr target = ArtMethodFromJniBinding(env, clazz, name, signature);

    std::lock_guard<std::mutex> lk(g_mutex);
    if (FindNamedHookLocked(env, clazz, name, signature) != g_hooks.end()) {
        return Status::kAlreadyHooked;
    }
    if (!target) return Status::kMethodNotFound;
    Status s = InstallHookLocked(env, clazz, name, signature, target, replacement, backup_out);
    if (s == Status::kOk) {
        if (original_flags_out) *original_flags_out = g_hooks.at(target).original_flags;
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
    if (auto s = CheckJniEntry(env); s != Status::kOk) return s;
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!reflected || !replacement) return Status::kInvalidArgument;
    ArtMethodPtr target = ArtMethodFromReflected(env, reflected);
    if (!target) return Status::kMethodNotFound;

    jclass declaring = DeclaringClassOfReflected(env, reflected);
    if (!declaring) return Status::kMethodNotFound;

    std::lock_guard<std::mutex> lk(g_mutex);
    if (g_hooks.find(target) != g_hooks.end()) {
        env->DeleteLocalRef(declaring);
        return Status::kAlreadyHooked;
    }
    if (GetAccessFlags(target) & kAccDefault) {
        env->DeleteLocalRef(declaring);
        return Status::kUnsupportedTarget;
    }
    Status s = InstallHookLocked(env, declaring, nullptr, nullptr, target, replacement, backup_out);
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
    if (auto s = CheckMethodRequest(env, name, signature); s != Status::kOk) return s;
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!clazz || !replacement) return Status::kInvalidArgument;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        auto it = FindNamedHookLocked(env, clazz, name, signature);
        if (it != g_hooks.end()) {
            SetEntryPointFromJni(it->second.quick_proxy ? it->second.quick_proxy : it->first,
                                 replacement);
            ++g_generation;
            return Status::kOk;
        }
    }
    for (unsigned attempt = 0; attempt < kMaxLifecycleRetries; ++attempt) {
        uint64_t generation = LifecycleGeneration();
        ArtMethodPtr target = ResolveInstalledTarget(env, clazz, name, signature);
        std::lock_guard<std::mutex> lk(g_mutex);
        if (g_generation != generation) continue;
        if (!target) return Status::kMethodNotFound;
        auto it = g_hooks.find(target);
        if (it == g_hooks.end()) return Status::kNotHooked;
        SetEntryPointFromJni(it->second.quick_proxy ? it->second.quick_proxy : target,
                             replacement);
        ++g_generation;
        return Status::kOk;
    }
    return Status::kInternalError;
}

Status RefreshBackup(JNIEnv* env, jclass clazz, const char* name,
                     const char* signature, jmethodID backup) {
    if (auto s = CheckMethodRequest(env, name, signature); s != Status::kOk) return s;
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!clazz || !backup) return Status::kInvalidArgument;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        auto it = FindNamedHookLocked(env, clazz, name, signature);
        if (it != g_hooks.end()) {
            return ArtMethodToMethodId(it->second.backup_storage) == backup
                       ? Status::kOk : Status::kInvalidArgument;
        }
    }
    for (unsigned attempt = 0; attempt < kMaxLifecycleRetries; ++attempt) {
        uint64_t generation = LifecycleGeneration();
        ArtMethodPtr target = ResolveInstalledTarget(env, clazz, name, signature);
        std::lock_guard<std::mutex> lk(g_mutex);
        if (g_generation != generation) continue;
        if (!target) return Status::kMethodNotFound;
        auto it = g_hooks.find(target);
        if (it == g_hooks.end()) return Status::kNotHooked;
        if (ArtMethodToMethodId(it->second.backup_storage) != backup) {
            return Status::kInvalidArgument;
        }
        return Status::kOk;
    }
    return Status::kInternalError;
}

Status HookEngine::Unhook(JNIEnv* env, jclass clazz, const char* name, const char* signature) {
    if (auto s = CheckMethodRequest(env, name, signature); s != Status::kOk) return s;
    if (!ReadyForHook()) return Status::kNotInitialized;
    if (!clazz) return Status::kInvalidArgument;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        auto it = FindNamedHookLocked(env, clazz, name, signature);
        if (it != g_hooks.end()) return UnhookEntryLocked(env, it, name, signature);
    }
    for (unsigned attempt = 0; attempt < kMaxLifecycleRetries; ++attempt) {
        uint64_t generation = LifecycleGeneration();
        ArtMethodPtr target = ResolveInstalledTarget(env, clazz, name, signature);
        std::lock_guard<std::mutex> lk(g_mutex);
        if (g_generation != generation) continue;
        if (!target) return Status::kMethodNotFound;
        auto it = g_hooks.find(target);
        if (it == g_hooks.end()) return Status::kNotHooked;

        return UnhookEntryLocked(env, it, name, signature);
    }
    return Status::kInternalError;
}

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
    return HookEngine::Hook(env, clazz, name, signature, replacement, backup_out, nullptr);
}

Status Hook(JNIEnv* env,
            const char* class_name,
            const char* name,
            const char* signature,
            void* replacement,
            void** backup_out) {
    if (auto s = CheckMethodRequest(env, name, signature); s != Status::kOk) return s;
    if (!class_name || !*class_name || !replacement) return Status::kInvalidArgument;
    if (!ReadyForHook()) return Status::kNotInitialized;
    jclass clazz = FindClassByName(env, class_name);
    if (!clazz) return Status::kMethodNotFound;
    Status s = HookEngine::Hook(env, clazz, name, signature, replacement, backup_out, nullptr);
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
    if (auto s = CheckMethodRequest(env, name, signature); s != Status::kOk) return s;
    if (!class_name || !*class_name) return Status::kInvalidArgument;
    if (!ReadyForHook()) return Status::kNotInitialized;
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
        case Status::kGcCriticalSectionUnavailable:
            return "kGcCriticalSectionUnavailable";
        case Status::kUnsupportedTarget:
            return "kUnsupportedTarget";
        case Status::kPendingException:
            return "kPendingException";
    }
    return "<unknown>";
}

}
