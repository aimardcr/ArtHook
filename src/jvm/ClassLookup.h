// SPDX-License-Identifier: Apache-2.0

#ifndef ARTHOOK_JVM_CLASSLOOKUP_H_
#define ARTHOOK_JVM_CLASSLOOKUP_H_

#include <jni.h>

namespace arthook {

jclass FindClassByName(JNIEnv* env, const char* name);

}

#endif
