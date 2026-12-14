// SPDX-License-Identifier: Apache-2.0
//
// Runtime-built probe dex. Loaded via InMemoryDexClassLoader so the probe
// class can't live in boot.oat. An instance native's quick entry is used
// to sample ART's generic JNI bridge without assuming a binary offset.

#ifndef ARTHOOK_PROBE_PROBE_H_
#define ARTHOOK_PROBE_PROBE_H_

#include <jni.h>

namespace arthook {

class Probe {
public:
    // Load a fresh probe class (its own InMemoryDexClassLoader) for the
    // self-test. Returns a local ref or nullptr. The class declares one
    // `public static native` method named MethodName(), signature "()V";
    // RegisterNatives it before use.
    static jclass LoadClass(JNIEnv* env);
    // A separate DEX variant with an instance native method. Its class is
    // kept alive by the returned local reference while Layout samples it.
    static jclass LoadInstanceClass(JNIEnv* env);
    // A Java method with signature ()I and body `return 42`, loaded in its
    // own classloader for non-native hook verification.
    static jclass LoadJavaClass(JNIEnv* env);
    // Java probe with an additional bytecode caller that invokes MethodName().
    // This tests interpreter-to-method dispatch, not only JNI invocation.
    static jclass LoadJavaCallerClass(JNIEnv* env);
    static constexpr unsigned kBackupPoolSize = 256;
    // A private class with 256 native method slots. Each slot can hold one
    // non-native backup and remains visible to ART's GC root visitor.
    static jclass LoadBackupPoolClass(JNIEnv* env);
    static void BackupPoolMethodName(unsigned index, char out[6]);
    static const char* MethodName();
    static const char* CallerMethodName();
};

}  // namespace arthook

#endif  // ARTHOOK_PROBE_PROBE_H_
