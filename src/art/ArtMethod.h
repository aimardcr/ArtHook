// SPDX-License-Identifier: Apache-2.0

#ifndef ARTHOOK_ART_ARTMETHOD_H_
#define ARTHOOK_ART_ARTMETHOD_H_

#include <jni.h>

#include <cstddef>
#include <cstdint>

namespace arthook {

using ArtMethodPtr = void*;

ArtMethodPtr ArtMethodFromMethodId(jmethodID id);
jmethodID ArtMethodToMethodId(ArtMethodPtr m);

ArtMethodPtr ArtMethodFromJniBinding(JNIEnv* env, jclass clazz, const char* name, const char* sig);

ArtMethodPtr ArtMethodFromReflected(JNIEnv* env, jobject reflected_method);

uint32_t GetAccessFlags(ArtMethodPtr m);
void SetAccessFlags(ArtMethodPtr m, uint32_t flags);

void* GetEntryPointFromJni(ArtMethodPtr m);
void SetEntryPointFromJni(ArtMethodPtr m, void* p);

void* GetEntryPointFromQuickCompiledCode(ArtMethodPtr m);
void SetEntryPointFromQuickCompiledCode(ArtMethodPtr m, void* p);

void CopyArtMethod(ArtMethodPtr dst, ArtMethodPtr src);

namespace detail {
void RefreshBackupClass(void* backup, void* target);
}

}

#endif
