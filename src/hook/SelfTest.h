// SPDX-License-Identifier: Apache-2.0

#ifndef ARTHOOK_HOOK_SELFTEST_H_
#define ARTHOOK_HOOK_SELFTEST_H_

#include <jni.h>

namespace arthook {

bool RunSelfTest(JNIEnv* env);

bool RunJavaDispatchSelfTest(JNIEnv* env);

}

#endif
