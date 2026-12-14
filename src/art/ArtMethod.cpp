// SPDX-License-Identifier: Apache-2.0

#include "art/ArtMethod.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

#include "art/AccessFlags.h"
#include "art/Layout.h"
#include "util/Log.h"
#include "util/Memory.h"

namespace arthook {

namespace {

std::mutex g_exec_mu;
std::atomic<jfieldID> g_exec_art_method_fid{nullptr};

void EnsureExecutableField(JNIEnv* env) {
    if (g_exec_art_method_fid.load()) return;
    std::lock_guard<std::mutex> lk(g_exec_mu);
    if (g_exec_art_method_fid.load()) return;

    jfieldID fid = nullptr;
    jclass exec = env->FindClass("java/lang/reflect/Executable");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (exec) {
        fid = env->GetFieldID(exec, "artMethod", "J");
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(exec);
    }
    if (!fid) {
        jclass m = env->FindClass("java/lang/reflect/Method");
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (m) {
            fid = env->GetFieldID(m, "artMethod", "J");
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(m);
        }
    }
    if (!fid) {
        LOGE("Executable.artMethod not found, will retry on next call");
    } else {
        g_exec_art_method_fid.store(fid);
        LOGI("Executable.artMethod field bound: fid=%p", fid);
    }
}

ArtMethodPtr ReadArtMethodField(JNIEnv* env, jobject reflected) {
    EnsureExecutableField(env);
    jfieldID fid = g_exec_art_method_fid.load();
    if (!fid) return nullptr;
    jlong v = env->GetLongField(reflected, fid);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    return reinterpret_cast<ArtMethodPtr>(static_cast<uintptr_t>(v));
}

bool ReadableRange(uintptr_t start, size_t length, bool* maps_available = nullptr) {
    if (maps_available) *maps_available = true;
    if (length > std::numeric_limits<uintptr_t>::max() - start) return false;
    FILE* maps = std::fopen("/proc/self/maps", "r");
    if (!maps) {
        if (maps_available) *maps_available = false;
        return false;
    }
    char line[512];
    bool readable = false;
    while (std::fgets(line, sizeof(line), maps)) {
        unsigned long long lo = 0, hi = 0;
        char permissions[5] = {};
        if (std::sscanf(line, "%llx-%llx %4s", &lo, &hi, permissions) == 3 &&
            permissions[0] == 'r' && start >= lo && start + length <= hi) {
            readable = true;
            break;
        }
    }
    std::fclose(maps);
    return readable;
}

ArtMethodPtr FindCopiedDefaultMethod(JNIEnv* env, jclass clazz, jmethodID canonical_id,
                                     bool* concrete_class) {
    *concrete_class = true;
    jclass class_class = env->FindClass("java/lang/Class");
    jclass method_class = env->FindClass("java/lang/reflect/Method");
    if (!class_class || !method_class) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (class_class) env->DeleteLocalRef(class_class);
        if (method_class) env->DeleteLocalRef(method_class);
        return nullptr;
    }
    jmethodID is_interface = env->GetMethodID(class_class, "isInterface", "()Z");
    jmethodID declared_methods = env->GetMethodID(class_class, "getDeclaredMethods",
                                                 "()[Ljava/lang/reflect/Method;");
    jmethodID constructors = env->GetMethodID(class_class, "getDeclaredConstructors",
                                               "()[Ljava/lang/reflect/Constructor;");
    jmethodID superclass = env->GetMethodID(class_class, "getSuperclass", "()Ljava/lang/Class;");
    jmethodID equals = env->GetMethodID(method_class, "equals", "(Ljava/lang/Object;)Z");
    if (!is_interface || !declared_methods || !constructors || !superclass || !equals ||
        env->ExceptionCheck()) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(class_class);
        env->DeleteLocalRef(method_class);
        return nullptr;
    }
    jboolean interface_class = env->CallBooleanMethod(clazz, is_interface);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        env->DeleteLocalRef(class_class);
        env->DeleteLocalRef(method_class);
        return nullptr;
    }
    if (interface_class) {
        *concrete_class = false;
        env->DeleteLocalRef(class_class);
        env->DeleteLocalRef(method_class);
        return nullptr;
    }
    jobject canonical = env->ToReflectedMethod(clazz, canonical_id, JNI_FALSE);
    if (!canonical || env->ExceptionCheck()) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(class_class);
        env->DeleteLocalRef(method_class);
        return nullptr;
    }

    const size_t stride = Layout().art_method_size;
    const size_t prefix = sizeof(void*);
    ArtMethodPtr found = nullptr;
    jclass current = static_cast<jclass>(env->NewLocalRef(clazz));
    while (current && !found) {
        std::vector<uintptr_t> declared;
        for (jmethodID getter : {declared_methods, constructors}) {
            jobjectArray array = static_cast<jobjectArray>(env->CallObjectMethod(current, getter));
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
                array = nullptr;
            }
            if (!array) continue;
            const jsize size = env->GetArrayLength(array);
            for (jsize i = 0; i < size; ++i) {
                jobject method = env->GetObjectArrayElement(array, i);
                ArtMethodPtr raw = method ? ReadArtMethodField(env, method) : nullptr;
                if (raw) declared.push_back(reinterpret_cast<uintptr_t>(raw));
                if (method) env->DeleteLocalRef(method);
            }
            env->DeleteLocalRef(array);
        }
        std::sort(declared.begin(), declared.end());
        declared.erase(std::unique(declared.begin(), declared.end()), declared.end());
        if (!declared.empty() && stride >= 16 && stride <= 256) {
            uintptr_t lowest = declared.front();
            for (size_t hidden = 0; hidden <= 1 && !found; ++hidden) {
                if (lowest < prefix + hidden * stride) continue;
                uintptr_t base = lowest - hidden * stride;
                uintptr_t header = base - prefix;
                if (base % prefix || !ReadableRange(header, prefix)) continue;
                uint32_t count = ReadU32(reinterpret_cast<void*>(header), 0);
                size_t first_copied = declared.size() + hidden;
                if (count <= first_copied || count > 65535 ||
                    !ReadableRange(header, prefix + static_cast<size_t>(count) * stride)) continue;
                if (hidden && (GetAccessFlags(reinterpret_cast<ArtMethodPtr>(base)) &
                               (kAccConstructor | kAccStatic)) !=
                                  (kAccConstructor | kAccStatic)) continue;
                bool complete_declared_segment = true;
                for (size_t i = hidden; i < first_copied; ++i) {
                    uintptr_t pointer = base + i * stride;
                    if (!std::binary_search(declared.begin(), declared.end(), pointer)) {
                        complete_declared_segment = false;
                        break;
                    }
                }
                if (!complete_declared_segment) continue;
                for (uint32_t i = static_cast<uint32_t>(first_copied); i < count; ++i) {
                    uintptr_t pointer = base + static_cast<size_t>(i) * stride;
                    ArtMethodPtr candidate = reinterpret_cast<ArtMethodPtr>(pointer);
                    jobject reflected = env->ToReflectedMethod(
                        current, reinterpret_cast<jmethodID>(candidate), JNI_FALSE);
                    if (env->ExceptionCheck()) {
                        env->ExceptionClear();
                        continue;
                    }
                    if (!reflected) continue;
                    bool same = env->CallBooleanMethod(reflected, equals, canonical);
                    if (env->ExceptionCheck()) {
                        env->ExceptionClear();
                        same = false;
                    }
                    if (same && ReadArtMethodField(env, reflected) == candidate) {
                        found = candidate;
                    }
                    env->DeleteLocalRef(reflected);
                    if (found) break;
                }
            }
        }
        jclass parent = found ? nullptr : static_cast<jclass>(env->CallObjectMethod(current, superclass));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            parent = nullptr;
        }
        env->DeleteLocalRef(current);
        current = parent;
    }
    env->DeleteLocalRef(canonical);
    env->DeleteLocalRef(class_class);
    env->DeleteLocalRef(method_class);
    return found;
}

}

ArtMethodPtr ArtMethodFromMethodId(jmethodID id) {
    return reinterpret_cast<ArtMethodPtr>(id);
}

jmethodID ArtMethodToMethodId(ArtMethodPtr m) {
    return reinterpret_cast<jmethodID>(m);
}

ArtMethodPtr ArtMethodFromJniBinding(JNIEnv* env, jclass clazz, const char* name, const char* sig) {
    if (!env || !clazz || !name || !sig) return nullptr;

    jmethodID id = env->GetMethodID(clazz, name, sig);
    bool is_static = false;
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (!id) {
        id = env->GetStaticMethodID(clazz, name, sig);
        if (env->ExceptionCheck()) env->ExceptionClear();
        is_static = (id != nullptr);
    }
    if (!id) return nullptr;

    uintptr_t v = reinterpret_cast<uintptr_t>(id);
    ArtMethodPtr out = nullptr;
    if ((v & 1u) == 0 && v > 0x10000) {
        out = reinterpret_cast<ArtMethodPtr>(id);
    } else {
        jobject reflected = env->ToReflectedMethod(clazz, id, is_static ? JNI_TRUE : JNI_FALSE);
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (!reflected) {
            LOGE("ToReflectedMethod failed for %s%s", name, sig);
            return nullptr;
        }
        out = ReadArtMethodField(env, reflected);
        env->DeleteLocalRef(reflected);
    }
    if (out && Layout().valid) {
        bool maps_available = false;
        if (!ReadableRange(reinterpret_cast<uintptr_t>(out), Layout().art_method_size,
                           &maps_available) && maps_available) {
            LOGE("Unmapped ArtMethod for %s%s (id=%p raw=%p)", name, sig, id, out);
            return nullptr;
        }
    }
    if (out && Layout().valid && !is_static && (GetAccessFlags(out) & kAccDefault)) {
        bool concrete_class = false;
        ArtMethodPtr copy = FindCopiedDefaultMethod(env, clazz, id, &concrete_class);
        if (copy) out = copy;
        else if (concrete_class) {
            LOGE("Copied default method not found for %s%s", name, sig);
            return nullptr;
        }
    }
    return out;
}

ArtMethodPtr ArtMethodFromReflected(JNIEnv* env, jobject reflected) {
    if (!env || !reflected) return nullptr;
    return ReadArtMethodField(env, reflected);
}

uint32_t GetAccessFlags(ArtMethodPtr m) {
    auto* field = reinterpret_cast<const uint32_t*>(
        static_cast<const uint8_t*>(m) + Layout().offset_access_flags);
    return __atomic_load_n(field, __ATOMIC_RELAXED);
}

void SetAccessFlags(ArtMethodPtr m, uint32_t flags) {
    auto* field = reinterpret_cast<uint32_t*>(
        static_cast<uint8_t*>(m) + Layout().offset_access_flags);
    __atomic_store_n(field, flags, __ATOMIC_RELAXED);
}

void* GetEntryPointFromJni(ArtMethodPtr m) {
    auto* field = reinterpret_cast<const uintptr_t*>(
        static_cast<const uint8_t*>(m) + Layout().offset_entry_point_jni);
    return reinterpret_cast<void*>(__atomic_load_n(field, __ATOMIC_RELAXED));
}

void SetEntryPointFromJni(ArtMethodPtr m, void* p) {
    auto* field = reinterpret_cast<uintptr_t*>(
        static_cast<uint8_t*>(m) + Layout().offset_entry_point_jni);
    __atomic_store_n(field, reinterpret_cast<uintptr_t>(p), __ATOMIC_RELAXED);
}

void* GetEntryPointFromQuickCompiledCode(ArtMethodPtr m) {
    auto* field = reinterpret_cast<const uintptr_t*>(
        static_cast<const uint8_t*>(m) + Layout().offset_entry_point_quick_code);
    return reinterpret_cast<void*>(__atomic_load_n(field, __ATOMIC_RELAXED));
}

void SetEntryPointFromQuickCompiledCode(ArtMethodPtr m, void* p) {
    auto* field = reinterpret_cast<uintptr_t*>(
        static_cast<uint8_t*>(m) + Layout().offset_entry_point_quick_code);
    __atomic_store_n(field, reinterpret_cast<uintptr_t>(p), __ATOMIC_RELAXED);
}

void CopyArtMethod(ArtMethodPtr dst, ArtMethodPtr src) {
    std::memcpy(dst, src, Layout().art_method_size);
}

namespace detail {
void RefreshBackupClass(void* backup, void* target) {
    (void)backup;
    (void)target;
}
}

}
