// SPDX-License-Identifier: Apache-2.0
// Standard JNI controls for the test app. No ArtHook or private ART APIs.
#include <jni.h>

#include <climits>
#include <cstring>
#include <thread>

extern "C" {

JNIEXPORT jstring JNICALL Java_com_ak4ne_arthooktest_testkit_ArtJniChecks_abi(JNIEnv* env, jclass) {
    return env->NewStringUTF(ARTHOOK_TEST_ABI);
}

JNIEXPORT jint JNICALL Java_com_ak4ne_arthooktest_testkit_ArtJniChecks_pointerBits(JNIEnv*,
                                                                                   jclass) {
    return sizeof(void*) * CHAR_BIT;
}

JNIEXPORT jlongArray JNICALL Java_com_ak4ne_arthooktest_testkit_ArtJniChecks_arguments(JNIEnv* env,
                                                                                       jclass,
                                                                                       jboolean z,
                                                                                       jbyte b,
                                                                                       jchar c,
                                                                                       jshort s,
                                                                                       jint i,
                                                                                       jlong j,
                                                                                       jfloat f,
                                                                                       jdouble d) {
    jint float_bits;
    jlong double_bits;
    std::memcpy(&float_bits, &f, sizeof(float_bits));
    std::memcpy(&double_bits, &d, sizeof(double_bits));
    const jlong values[] = {z, b, c, s, i, j, float_bits, double_bits};
    constexpr jsize count = sizeof(values) / sizeof(values[0]);
    jlongArray result = env->NewLongArray(count);
    if (result) env->SetLongArrayRegion(result, 0, count, values);
    return result;
}

JNIEXPORT jstring JNICALL Java_com_ak4ne_arthooktest_testkit_ArtJniChecks_copyString(
    JNIEnv* env, jclass, jstring value) {
    if (!value) return nullptr;
    jsize length = env->GetStringLength(value);
    const jchar* chars = env->GetStringChars(value, nullptr);
    if (!chars) return nullptr;
    jstring result = env->NewString(chars, length);
    env->ReleaseStringChars(value, chars);
    return result;
}

JNIEXPORT jobject JNICALL Java_com_ak4ne_arthooktest_testkit_ArtJniChecks_retainDuring(
    JNIEnv* env, jclass, jobject create, jobject action) {
    jclass factory = env->GetObjectClass(create);
    if (!factory) return nullptr;
    jmethodID call = env->GetMethodID(factory, "call", "()Ljava/lang/Object;");
    if (!call) return nullptr;
    jclass callback = env->GetObjectClass(action);
    if (!callback) return nullptr;
    jmethodID run = env->GetMethodID(callback, "run", "()V");
    if (!run) return nullptr;

    jobject local = env->CallObjectMethod(create, call);
    if (env->ExceptionCheck() || !local) return nullptr;
    jobject retained = env->NewGlobalRef(local);
    env->DeleteLocalRef(local);
    if (!retained) return nullptr;

    env->CallVoidMethod(action, run);
    // Release the reference even with a pending Java exception. Leave it pending.
    jobject result = env->ExceptionCheck() ? nullptr : env->NewLocalRef(retained);
    env->DeleteGlobalRef(retained);
    return result;
}

JNIEXPORT jstring JNICALL Java_com_ak4ne_arthooktest_testkit_ArtJniChecks_checkNativeThread(
    JNIEnv* env, jclass) {
    JavaVM* vm = nullptr;
    if (env->GetJavaVM(&vm) != JNI_OK) return env->NewStringUTF("GetJavaVM failed");

    // Only the JavaVM is shared. The worker must obtain its own JNIEnv.
    const char* status = "expected a detached thread";
    std::thread worker([vm, &status] {
        void* current = nullptr;
        if (vm->GetEnv(&current, JNI_VERSION_1_6) != JNI_EDETACHED) return;
        JNIEnv* local = nullptr;
        status = "attach failed";
        if (vm->AttachCurrentThread(&local, nullptr) != JNI_OK) return;
        bool valid = vm->GetEnv(&current, JNI_VERSION_1_6) == JNI_OK && current == local &&
                     local->GetVersion() >= JNI_VERSION_1_6;
        status = "detach failed";
        if (vm->DetachCurrentThread() != JNI_OK) return;
        if (vm->GetEnv(&current, JNI_VERSION_1_6) != JNI_EDETACHED) return;
        status = valid ? "ok" : "unexpected thread environment";
    });
    worker.join();
    return env->NewStringUTF(status);
}

}  // extern "C"
