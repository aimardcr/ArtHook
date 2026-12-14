// SPDX-License-Identifier: Apache-2.0
//
// Device preflight: exercise both native and Java method dispatch, including
// backup invocation and restoration, on fresh private probe classes.

#include "hook/SelfTest.h"

#include <atomic>

#include "arthook/ArtHook.h"
#include "probe/Probe.h"
#include "util/Log.h"

namespace arthook {

namespace {

constexpr jint kOrigMagic = 0x0A10A1;
constexpr jint kHookMagic = 0x0B20B2;
constexpr jint kJavaOrigMagic = 42;
constexpr jint kJavaHookMagic = 77;

std::atomic<jint> g_orig_ran{0};
std::atomic<jint> g_hook_ran{0};
void* g_backup = nullptr;
std::atomic<bool> g_java_hook_ran{false};

void SelfTestOrig(JNIEnv*, jclass) { g_orig_ran.store(kOrigMagic); }

void SelfTestHook(JNIEnv* env, jclass cls) {
    g_hook_ran.store(kHookMagic);
    // Prove the backup is callable from inside the replacement.
    if (g_backup) reinterpret_cast<void (*)(JNIEnv*, jclass)>(g_backup)(env, cls);
}

jint SelfTestJavaHook(JNIEnv*, jclass) {
    g_java_hook_ran = true;
    return kJavaHookMagic;
}

bool RunJavaSelfTest(JNIEnv* env, bool capability_probe) {
    jclass cls = Probe::LoadJavaCallerClass(env);
    if (!cls) {
        LOGE("SelfTest: could not load Java probe class");
        return false;
    }
    const char* name = Probe::MethodName();
    jmethodID mid = env->GetStaticMethodID(cls, name, "()I");
    if (!mid || env->ExceptionCheck()) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
        LOGE("SelfTest: could not resolve Java probe method");
        return false;
    }
    jmethodID caller = env->GetStaticMethodID(cls, Probe::CallerMethodName(), "()I");
    if (!caller || env->ExceptionCheck()) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
        LOGE("SelfTest: could not resolve Java probe caller");
        return false;
    }

    jint original = env->CallStaticIntMethod(cls, mid);
    bool original_ok = !env->ExceptionCheck() && original == kJavaOrigMagic;
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (!original_ok) {
        env->DeleteLocalRef(cls);
        LOGE("SelfTest: Java probe did not return its original value");
        return false;
    }

    void* backup = nullptr;
    Status hook_status = Hook(env, cls, name, "()I",
                              reinterpret_cast<void*>(&SelfTestJavaHook), &backup);
    if (hook_status != Status::kOk) {
        env->DeleteLocalRef(cls);
        LOGE("SelfTest: Java Hook failed (%s)", StatusToString(hook_status));
        return false;
    }

    g_java_hook_ran = false;
    jint hooked = env->CallStaticIntMethod(cls, mid);
    bool jni_hook_ok = !env->ExceptionCheck() && hooked == kJavaHookMagic && g_java_hook_ran.load();
    if (env->ExceptionCheck()) env->ExceptionClear();
    g_java_hook_ran = false;
    jint via_java = env->CallStaticIntMethod(cls, caller);
    bool java_hook_ok = !env->ExceptionCheck() && via_java == kJavaHookMagic &&
                        g_java_hook_ran.load();
    if (env->ExceptionCheck()) env->ExceptionClear();

    bool backup_ok = false;
    if (backup && RefreshBackup(env, cls, name, "()I", reinterpret_cast<jmethodID>(backup))
                      == Status::kOk) {
        jint backed_up = env->CallStaticIntMethod(cls, reinterpret_cast<jmethodID>(backup));
        backup_ok = !env->ExceptionCheck() && backed_up == kJavaOrigMagic;
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    Status unhook_status = Unhook(env, cls, name, "()I");
    bool restored = false;
    if (unhook_status == Status::kOk) {
        jint after = env->CallStaticIntMethod(cls, caller);
        restored = !env->ExceptionCheck() && after == kJavaOrigMagic;
        if (env->ExceptionCheck()) env->ExceptionClear();
    } else {
        LOGE("SelfTest: Java Unhook failed (%s)", StatusToString(unhook_status));
    }
    env->DeleteLocalRef(cls);

    bool passed = jni_hook_ok && java_hook_ok && backup_ok && restored;
    if (passed) {
        LOGI("SelfTest: Java dispatch verified on this device");
    } else if (capability_probe) {
        LOGI("quick proxy probe: jni=%d java=%d value=%d backup=%d restore=%d",
             jni_hook_ok, java_hook_ok, via_java, backup_ok, restored);
    } else {
        LOGE("SelfTest: Java dispatch failed: jni=%d java=%d value=%d backup=%d restore=%d",
             jni_hook_ok, java_hook_ok, via_java, backup_ok, restored);
    }
    return passed;
}

}  // namespace

bool RunJavaDispatchSelfTest(JNIEnv* env) {
    return RunJavaSelfTest(env, true);
}

bool RunSelfTest(JNIEnv* env) {
    if (!env) return false;

    jclass cls = Probe::LoadClass(env);
    const char* name = Probe::MethodName();
    if (!cls || !name) {
        LOGE("SelfTest: could not load probe class");
        return false;
    }

    bool result = false;
    JNINativeMethod nm{const_cast<char*>(name), const_cast<char*>("()V"),
                       reinterpret_cast<void*>(&SelfTestOrig)};
    jmethodID mid = nullptr;
    if (env->RegisterNatives(cls, &nm, 1) != JNI_OK) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        LOGE("SelfTest: RegisterNatives failed");
    } else if ((mid = env->GetStaticMethodID(cls, name, "()V")) == nullptr) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        LOGE("SelfTest: GetStaticMethodID failed");
    } else {
        g_orig_ran = 0;
        g_hook_ran = 0;
        g_backup = nullptr;

        Status s = Hook(env, cls, name, "()V", reinterpret_cast<void*>(&SelfTestHook), &g_backup);
        if (s != Status::kOk) {
            LOGE("SelfTest: Hook failed (%s)", StatusToString(s));
        } else {
            env->CallStaticVoidMethod(cls, mid);  // -> SelfTestHook -> backup
            if (env->ExceptionCheck()) env->ExceptionClear();
            bool hook_fired = g_hook_ran.load() == kHookMagic;
            bool backup_ok = g_orig_ran.load() == kOrigMagic;

            Status unhook_status = Unhook(env, cls, name, "()V");
            bool restored = false;
            if (unhook_status == Status::kOk) {
                g_orig_ran = 0;
                g_hook_ran = 0;
                env->CallStaticVoidMethod(cls, mid);  // -> original again
                if (env->ExceptionCheck()) env->ExceptionClear();
                restored = g_orig_ran.load() == kOrigMagic && g_hook_ran.load() != kHookMagic;
            } else {
                LOGE("SelfTest: Unhook failed (%s)", StatusToString(unhook_status));
            }

            if (hook_fired && backup_ok && restored) {
                result = true;
                LOGI("SelfTest: hooking verified on this device");
            } else {
                LOGE("SelfTest failed: replacement=%d backup=%d restore=%d", hook_fired, backup_ok,
                     restored);
            }
        }
    }

    env->DeleteLocalRef(cls);
    return result && RunJavaSelfTest(env, false);
}

}  // namespace arthook
