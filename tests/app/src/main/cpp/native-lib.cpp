// Test app entry point: arthook initialization, registered-native targets,
// diagnostic helpers (ABI, initialization, RSS, fd count).

#include <android/log.h>
#include <jni.h>

#include <dirent.h>
#include <unistd.h>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include <arthook/ArtHook.h>

#define TAG "arthook-test"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

static jint g_preinit_hook_status = -1;

// Targets.nativeAddJni is bound via RegisterNatives (not name-based
// lookup) so the "native_registered" test can verify hooking that path.

static jint Native_addJni(JNIEnv*, jclass, jint a, jint b) {
    return a + b;
}

static bool RegisterTargets(JNIEnv* env) {
    jclass cls = env->FindClass("com/ak4ne/arthooktest/Targets");
    if (!cls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        LOGE("Targets class not found");
        return false;
    }
    JNINativeMethod m[] = {
        {"nativeAddJni", "(II)I", reinterpret_cast<void*>(&Native_addJni)},
    };
    int rc = env->RegisterNatives(cls, m, sizeof(m) / sizeof(m[0]));
    env->DeleteLocalRef(cls);
    if (rc != JNI_OK) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        LOGE("RegisterNatives failed");
        return false;
    }
    return true;
}

// ---- Diagnostics ---------------------------------------------------------

extern "C" {

JNIEXPORT jint JNICALL Java_com_ak4ne_arthooktest_Targets_nativeLazyAdd(
    JNIEnv*, jclass, jint a, jint b) {
    return a + b;
}

JNIEXPORT jstring JNICALL Java_com_ak4ne_arthooktest_testkit_NativeBridge_nativeAbi(JNIEnv* env,
                                                                                   jclass) {
    return env->NewStringUTF(ARTHOOK_TEST_ABI);
}

JNIEXPORT jboolean JNICALL Java_com_ak4ne_arthooktest_testkit_NativeBridge_isInitialized(
    JNIEnv*, jclass) {
    return arthook::IsInitialized() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jlong JNICALL Java_com_ak4ne_arthooktest_testkit_NativeBridge_processRssKb(JNIEnv*,
                                                                                     jclass) {
    FILE* f = std::fopen("/proc/self/status", "r");
    if (!f) return -1;
    char line[256];
    int64_t rss = -1;
    while (std::fgets(line, sizeof(line), f)) {
        if (std::sscanf(line, "VmRSS: %" SCNd64 " kB", &rss) == 1) break;
    }
    std::fclose(f);
    return static_cast<jlong>(rss);
}

JNIEXPORT jint JNICALL Java_com_ak4ne_arthooktest_testkit_NativeBridge_openFdCount(JNIEnv*,
                                                                                   jclass) {
    DIR* d = ::opendir("/proc/self/fd");
    if (!d) return -1;
    char own_fd[16];
    std::snprintf(own_fd, sizeof(own_fd), "%d", ::dirfd(d));
    int n = 0;
    for (;;) {
        errno = 0;
        const dirent* e = ::readdir(d);
        if (!e) {
            if (errno != 0) n = -1;
            break;
        }
        if (e->d_name[0] == '.' || std::strcmp(e->d_name, own_fd) == 0) continue;
        ++n;
    }
    ::closedir(d);
    return n;
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;

    g_preinit_hook_status = static_cast<jint>(
        arthook::Hook(env, static_cast<jclass>(nullptr), nullptr, nullptr, nullptr, nullptr));
    arthook::Status s = arthook::Initialize(env, true);
    if (s != arthook::Status::kOk) {
        LOGE("arthook::Initialize failed at JNI_OnLoad: %s", arthook::StatusToString(s));
    } else {
        LOGI("arthook initialized");
    }

    if (!RegisterTargets(env)) {
        LOGE("Failed to register native targets, tests of native-bound methods will fail");
    }
    return JNI_VERSION_1_6;
}

JNIEXPORT jint JNICALL Java_com_ak4ne_arthooktest_testkit_NativeBridge_preinitHookStatus(
    JNIEnv*, jclass) {
    return g_preinit_hook_status;
}

}  // extern "C"
