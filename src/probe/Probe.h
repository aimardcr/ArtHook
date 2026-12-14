// SPDX-License-Identifier: Apache-2.0

#ifndef ARTHOOK_PROBE_PROBE_H_
#define ARTHOOK_PROBE_PROBE_H_

#include <jni.h>

namespace arthook {

class Probe {
public:
    static jclass LoadClass(JNIEnv* env);
    static jclass LoadInstanceClass(JNIEnv* env);
    static jclass LoadJavaClass(JNIEnv* env);
    static jclass LoadJavaCallerClass(JNIEnv* env);
    static constexpr unsigned kBackupPoolSize = 256;
    static jclass LoadBackupPoolClass(JNIEnv* env);
    static void BackupPoolMethodName(unsigned index, char out[6]);
    static const char* MethodName();
    static const char* CallerMethodName();
};

}

#endif
