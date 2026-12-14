// SPDX-License-Identifier: Apache-2.0

#ifndef ARTHOOK_HOOKED_H_
#define ARTHOOK_HOOKED_H_

#include <jni.h>

#include <string>
#include <type_traits>

#include "arthook/ArtHook.h"

namespace arthook {

namespace detail {
void RefreshBackupClass(void* backup, void* target);
}

class Hooked {
public:
    Hooked() = default;
    Hooked(const Hooked&) = delete;
    Hooked& operator=(const Hooked&) = delete;
    Hooked(Hooked&& other) noexcept;
    Hooked& operator=(Hooked&& other) noexcept;
    ~Hooked();

    Status install(
        JNIEnv* env, jclass clazz, const char* name, const char* signature, void* replacement);

    Status install(JNIEnv* env,
                   const char* class_name,
                   const char* name,
                   const char* signature,
                   void* replacement);

    Status replace(JNIEnv* env, void* replacement);

    Status release(JNIEnv* env);

    bool installed() const { return decl_ != nullptr; }
    bool target_is_native() const { return backup_jm_ == nullptr && installed(); }
    bool target_is_static() const { return is_static_; }

    template <class Ret, class... Args>
    Ret invoke(JNIEnv* env, jobject thiz, Args... args) const;

private:
    void* backup_fn_ = nullptr;
    jmethodID backup_jm_ = nullptr;
    void* target_ = nullptr;
    jclass decl_ = nullptr;
    bool is_static_ = false;
    std::string name_;
    std::string sig_;
};

template <class Ret, class... Args>
Ret Hooked::invoke(JNIEnv* env, jobject thiz, Args... args) const {
    if (backup_fn_) {
        if (is_static_) {
            using FnStatic = Ret (*)(JNIEnv*, jclass, Args...);
            return reinterpret_cast<FnStatic>(backup_fn_)(env, decl_, args...);
        }
        using FnInstance = Ret (*)(JNIEnv*, jobject, Args...);
        return reinterpret_cast<FnInstance>(backup_fn_)(env, thiz, args...);
    }

#define ARTHOOK_DISPATCH(Suffix)                                              \
    (is_static_ ? env->CallStatic##Suffix##Method(decl_, backup_jm_, args...) \
                : env->CallNonvirtual##Suffix##Method(thiz, decl_, backup_jm_, args...))

    if constexpr (std::is_same_v<Ret, void>)
        return ARTHOOK_DISPATCH(Void);
    else if constexpr (std::is_same_v<Ret, jboolean>)
        return ARTHOOK_DISPATCH(Boolean);
    else if constexpr (std::is_same_v<Ret, jbyte>)
        return ARTHOOK_DISPATCH(Byte);
    else if constexpr (std::is_same_v<Ret, jchar>)
        return ARTHOOK_DISPATCH(Char);
    else if constexpr (std::is_same_v<Ret, jshort>)
        return ARTHOOK_DISPATCH(Short);
    else if constexpr (std::is_same_v<Ret, jint>)
        return ARTHOOK_DISPATCH(Int);
    else if constexpr (std::is_same_v<Ret, jlong>)
        return ARTHOOK_DISPATCH(Long);
    else if constexpr (std::is_same_v<Ret, jfloat>)
        return ARTHOOK_DISPATCH(Float);
    else if constexpr (std::is_same_v<Ret, jdouble>)
        return ARTHOOK_DISPATCH(Double);
    else
        return reinterpret_cast<Ret>(ARTHOOK_DISPATCH(Object));

#undef ARTHOOK_DISPATCH
}

}

#endif
