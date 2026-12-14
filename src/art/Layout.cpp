// SPDX-License-Identifier: Apache-2.0
//
// Runtime ArtMethod layout discovery. Probes java.lang.Object to derive the
// four numbers we need (size, access_flags offset, JNI entry offset, quick
// entry offset) without hardcoding any per-version constants.

#include "art/Layout.h"

#include <dlfcn.h>
#include <link.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <sys/system_properties.h>
#include <vector>

#include "art/AccessFlags.h"
#include "art/ArtMethod.h"
#include "elf/ElfResolver.h"
#include "probe/Probe.h"
#include "util/Log.h"
#include "util/Memory.h"

namespace arthook {

namespace {

ArtMethodLayout g_layout;
uintptr_t g_libart_base = 0;
uintptr_t g_libart_end = 0;

bool FindLibartRange() {
    struct Ctx {
        uintptr_t base = 0;
        uintptr_t end = 0;
    } ctx;
    dl_iterate_phdr(
        [](struct dl_phdr_info* info, size_t, void* data) -> int {
            const char* n = info->dlpi_name ? info->dlpi_name : "";
            if (!std::strstr(n, "libart.so")) return 0;
            auto* c = static_cast<Ctx*>(data);
            uintptr_t lo = static_cast<uintptr_t>(-1), hi = 0;
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const ElfW(Phdr)& ph = info->dlpi_phdr[i];
                if (ph.p_type != PT_LOAD) continue;
                uintptr_t seg = info->dlpi_addr + ph.p_vaddr;
                if (seg < lo) lo = seg;
                if (seg + ph.p_memsz > hi) hi = seg + ph.p_memsz;
            }
            c->base = lo;
            c->end = hi;
            return 1;
        },
        &ctx);
    if (!ctx.base || ctx.end <= ctx.base) return false;
    g_libart_base = ctx.base;
    g_libart_end = ctx.end;
    LOGI("libart.so loaded at [%p, %p]",
         reinterpret_cast<void*>(g_libart_base),
         reinterpret_cast<void*>(g_libart_end));
    return true;
}

bool PointsIntoLibart(uintptr_t p) {
    return p >= g_libart_base && p < g_libart_end;
}

// A usable bridge is the generic-JNI trampoline, not the interpreter bridge
// or resolution trampoline (installing those crashes or silently no-ops).
bool BridgeUsable(uintptr_t cand) {
    if (!PointsIntoLibart(cand)) return false;
    static uintptr_t interp =
        reinterpret_cast<uintptr_t>(ResolveLibartSymbol("art_quick_to_interpreter_bridge"));
    static uintptr_t resol =
        reinterpret_cast<uintptr_t>(ResolveLibartSymbol("art_quick_resolution_trampoline"));
    if (interp && cand == interp) return false;
    if (resol && cand == resol) return false;
    return true;
}

void* ProbeThreadQuickEntries() {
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
    uintptr_t current = tls ? reinterpret_cast<uintptr_t>(tls[7]) : 0;
#if defined(__aarch64__)
    current &= 0x00ffffffffffffffULL;  // Bionic heap pointer tag.
#endif
    void* libm = dlopen("libm.so", RTLD_NOW | RTLD_LOCAL);
    void* cos_fn = libm ? dlsym(libm, "cos") : nullptr;
    void* sin_fn = libm ? dlsym(libm, "sin") : nullptr;
    void* acos_fn = libm ? dlsym(libm, "acos") : nullptr;
    void* asin_fn = libm ? dlsym(libm, "asin") : nullptr;
    if (!current || !cos_fn || !sin_fn || !acos_fn || !asin_fn) return nullptr;
    FILE* maps = std::fopen("/proc/self/maps", "r");
    if (!maps) return nullptr;
    char line[512];
    uintptr_t map_end = 0;
    while (std::fgets(line, sizeof(line), maps)) {
        unsigned long long lo = 0, hi = 0;
        char perms[5] = {};
        if (std::sscanf(line, "%llx-%llx %4s", &lo, &hi, perms) == 3 &&
            current >= lo && current < hi && perms[0] == 'r') {
            map_end = static_cast<uintptr_t>(hi);
            break;
        }
    }
    std::fclose(maps);
    uintptr_t end = std::min(map_end, current + 16384);
    for (uintptr_t p = current + 12 * sizeof(void*); p + 4 * sizeof(void*) <= end;
         p += sizeof(void*)) {
        auto* slots = reinterpret_cast<void**>(p);
        if (slots[0] == cos_fn && slots[1] == sin_fn &&
            slots[2] == acos_fn && slots[3] == asin_fn) {
            const int art_generation = ArtRuntimeGeneration();
            if (art_generation < 26 || art_generation > 37) return nullptr;
            // AOSP quick_entrypoints_list.h: generic JNI is seven slots
            // before Cos through ART 13, eight starting with ART 14.
            return slots[art_generation >= 34 ? -8 : -7];
        }
    }
    return nullptr;
}

// Methods of one class are stored contiguously. JNI IDs can be odd-valued
// indices on recent ART, so resolve each one to its underlying ArtMethod.
size_t DiscoverArtMethodSize(JNIEnv* env, jclass object_class) {
    static constexpr struct {
        const char* name;
        const char* sig;
    } kProbes[] = {
        {"hashCode", "()I"},
        {"equals", "(Ljava/lang/Object;)Z"},
        {"toString", "()Ljava/lang/String;"},
        {"getClass", "()Ljava/lang/Class;"},
        {"notify", "()V"},
        {"notifyAll", "()V"},
    };
    std::vector<uintptr_t> ids;
    for (const auto& p : kProbes) {
        ArtMethodPtr am = ArtMethodFromJniBinding(env, object_class, p.name, p.sig);
        if (am) ids.push_back(reinterpret_cast<uintptr_t>(am));
    }
    if (ids.size() < 3) {
        LOGE("size-probe: too few Object methods resolved (%zu)", ids.size());
        return 0;
    }
    std::sort(ids.begin(), ids.end());

    std::vector<size_t> diffs;
    for (size_t i = 1; i < ids.size(); ++i)
        diffs.push_back(static_cast<size_t>(ids[i] - ids[i - 1]));
    std::sort(diffs.begin(), diffs.end());

    size_t candidate = 0;
    for (size_t d : diffs)
        if (d >= 16 && d <= 4096) {
            candidate = d;
            break;
        }
    if (!candidate) {
        LOGE("size-probe: no plausible diff");
        return 0;
    }

    LOGI("ArtMethod size = %zu", candidate);
    return candidate;
}

// access_flags_ offset. Value-matching is unreliable (modern ART strips
// kAccNative from intrinsics, wait() is no longer native), so we find the
// unique word whose low halfword, for all four public probes, is a subset
// of {public,final,native} and includes kAccPublic.
size_t DiscoverAccessFlagsOffset(JNIEnv* env, jclass object_class, size_t am_size) {
    static constexpr struct {
        const char* name;
        const char* sig;
    } kMethods[] = {
        {"getClass", "()Ljava/lang/Class;"},
        {"notify", "()V"},
        {"hashCode", "()I"},
        {"toString", "()Ljava/lang/String;"},
    };
    constexpr size_t N = sizeof(kMethods) / sizeof(kMethods[0]);

    const void* ams[N] = {};
    for (size_t i = 0; i < N; ++i) {
        ArtMethodPtr am = ArtMethodFromJniBinding(env, object_class, kMethods[i].name,
                                                   kMethods[i].sig);
        if (!am) {
            LOGE("flags-probe: missing %s%s", kMethods[i].name, kMethods[i].sig);
            return static_cast<size_t>(-1);
        }
        ams[i] = am;
    }

    constexpr uint32_t kLowMask = kAccPublic | kAccFinal | kAccNative;  // 0x0111
    size_t candidate = static_cast<size_t>(-1);
    for (size_t off = 0; off + 4 <= am_size - 2 * sizeof(void*); off += 4) {
        bool ok = true;
        for (size_t i = 0; i < N; ++i) {
            uint32_t low = ReadU32(ams[i], off) & 0xFFFF;
            if ((low & kAccPublic) == 0 || (low & ~kLowMask) != 0) {
                ok = false;
                break;
            }
        }
        if (ok) {
            if (candidate != static_cast<size_t>(-1)) {
                LOGE("flags-probe: ambiguous offsets %zu and %zu", candidate, off);
                return static_cast<size_t>(-1);
            }
            candidate = off;
        }
    }

    if (candidate != static_cast<size_t>(-1)) {
        LOGI("access_flags_ offset = %zu", candidate);
        return candidate;
    }

    for (size_t i = 0; i < N; ++i)
        for (size_t off = 0; off + 4 <= am_size; off += 4)
            LOGE("flags-probe dump: %s@%zu = 0x%08x", kMethods[i].name, off, ReadU32(ams[i], off));
    LOGE("flags-probe: no offset matches {public,final,native} signature");
    return static_cast<size_t>(-1);
}

// Entry offsets fall out of am_size (trailing PtrSizedFields = data_,
// quick_code). The JNI bridge (art_quick_generic_jni_trampoline, for
// non-native hooks) is sampled from an instance native, then found by symbol,
// ART's thread quick-entry table, or Object native method. If all fail,
// hooks return kNoJniBridge.
struct EntryPointOffsets {
    size_t jni;
    size_t quick;
    void* jni_bridge;
    void* jni_lookup_stub;
    bool valid;
};

void InstanceProbeDummy(JNIEnv*, jobject) {}

void* SampleInstanceNativeBridge(JNIEnv* env, size_t jni_offset, size_t quick_offset,
                                 void** lookup_stub) {
    jclass instance = Probe::LoadInstanceClass(env);
    if (!instance) return nullptr;

    void* candidate = nullptr;
    ArtMethodPtr am = ArtMethodFromJniBinding(env, instance, Probe::MethodName(), "()V");
    if (am) {
        *lookup_stub = reinterpret_cast<void*>(ReadUintPtr(am, jni_offset));
        uintptr_t before = ReadUintPtr(am, quick_offset);
        JNINativeMethod native{const_cast<char*>(Probe::MethodName()), const_cast<char*>("()V"),
                              reinterpret_cast<void*>(&InstanceProbeDummy)};
        if (env->RegisterNatives(instance, &native, 1) == JNI_OK) {
            uintptr_t after = ReadUintPtr(am, quick_offset);
            LOGI("instance native probe: quick before=%p after=%p",
                 reinterpret_cast<void*>(before), reinterpret_cast<void*>(after));
            if (before == after && BridgeUsable(after)) {
                candidate = reinterpret_cast<void*>(after);
            }
        }
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(instance);
    return candidate;
}

EntryPointOffsets DiscoverEntryPointOffsets(JNIEnv* env, jclass object_class, size_t am_size) {
    EntryPointOffsets out{};
    if (am_size < 2 * sizeof(void*)) {
        LOGE("entry-probe: ArtMethod size %zu too small", am_size);
        return out;
    }
    out.quick = am_size - sizeof(void*);
    out.jni = am_size - 2 * sizeof(void*);

    if (void* bridge = SampleInstanceNativeBridge(env, out.jni, out.quick,
                                                  &out.jni_lookup_stub)) {
        out.jni_bridge = bridge;
        LOGI("entry offsets: jni=%zu quick=%zu bridge=%p (instance native probe)",
             out.jni, out.quick, bridge);
        out.valid = true;
        return out;
    }

    if (void* sym = ResolveLibartSymbol("art_quick_generic_jni_trampoline");
        sym && BridgeUsable(reinterpret_cast<uintptr_t>(sym))) {
        out.jni_bridge = sym;
        LOGI("entry offsets: jni=%zu quick=%zu bridge=%p (via .dynsym)",
             out.jni, out.quick, out.jni_bridge);
        out.valid = true;
        return out;
    }
    if (void* entry = ProbeThreadQuickEntries();
        entry && PointsIntoLibart(reinterpret_cast<uintptr_t>(entry))) {
        out.jni_bridge = entry;
        LOGI("entry offsets: jni=%zu quick=%zu bridge=%p (thread quick entrypoints)",
             out.jni, out.quick, entry);
        out.valid = true;
        return out;
    }

    static constexpr struct {
        const char* name;
        const char* sig;
    } kProbes[] = {
        {"notify", "()V"},
        {"notifyAll", "()V"},
        {"clone", "()Ljava/lang/Object;"},
        {"wait", "(JI)V"},
        {"hashCode", "()I"},
        {"getClass", "()Ljava/lang/Class;"},
    };
    for (const auto& p : kProbes) {
        ArtMethodPtr am = ArtMethodFromJniBinding(env, object_class, p.name, p.sig);
        if (!am) continue;
        uintptr_t q = ReadUintPtr(am, out.quick);
        if (BridgeUsable(q)) {
            out.jni_bridge = reinterpret_cast<void*>(q);
            LOGI("entry offsets: jni=%zu quick=%zu bridge=%p (from Object.%s)",
                 out.jni,
                 out.quick,
                 out.jni_bridge,
                 p.name);
            out.valid = true;
            return out;
        }
    }

    LOGW("no JNI bridge captured; non-native hooks unavailable on this device");
    out.valid = true;
    return out;
}

}  // namespace

int ArtRuntimeGeneration() {
    static const int generation = [] {
        char sdk[PROP_VALUE_MAX] = {};
        if (__system_property_get("ro.build.version.sdk", sdk) <= 0) return 0;
        int result = std::atoi(sdk);
        FILE* mounts = std::fopen("/proc/self/mountinfo", "r");
        if (mounts) {
            char line[1024];
            while (std::fgets(line, sizeof(line), mounts)) {
                const char* at = std::strstr(line, "/apex/com.android.art@");
                if (!at) continue;
                at += std::strlen("/apex/com.android.art@");
                const unsigned long long version = std::strtoull(at, nullptr, 10);
                if (version >= 260000000ULL) {
                    result = static_cast<int>(version / 10000000ULL);
                }
                break;
            }
            std::fclose(mounts);
        }
        return result;
    }();
    return generation;
}

const ArtMethodLayout& Layout() {
    return g_layout;
}

bool DiscoverLayout(JNIEnv* env) {
    if (g_layout.valid) return true;

    if (!FindLibartRange()) {
        LOGE("DiscoverLayout: cannot locate libart.so mapping");
        return false;
    }

    jclass object_class = env->FindClass("java/lang/Object");
    if (!object_class) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        LOGE("DiscoverLayout: FindClass(java.lang.Object) failed");
        return false;
    }

    size_t am_size = DiscoverArtMethodSize(env, object_class);
    if (!am_size) {
        env->DeleteLocalRef(object_class);
        return false;
    }
    size_t af_off = DiscoverAccessFlagsOffset(env, object_class, am_size);
    if (af_off == static_cast<size_t>(-1)) {
        env->DeleteLocalRef(object_class);
        return false;
    }
    EntryPointOffsets eps = DiscoverEntryPointOffsets(env, object_class, am_size);
    env->DeleteLocalRef(object_class);
    if (!eps.valid) return false;

    g_layout.art_method_size = am_size;
    g_layout.offset_access_flags = af_off;
    g_layout.offset_entry_point_jni = eps.jni;
    g_layout.offset_entry_point_quick_code = eps.quick;
    g_layout.jni_bridge_quick_entry = eps.jni_bridge;
    g_layout.jni_lookup_stub = eps.jni_lookup_stub;
    g_layout.valid = true;

    LOGI("Layout discovered: size=%zu af=%zu jni=%zu quick=%zu",
         am_size,
         af_off,
         eps.jni,
         eps.quick);
    return true;
}

}  // namespace arthook
