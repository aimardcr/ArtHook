// SPDX-License-Identifier: Apache-2.0

#ifndef ARTHOOK_ART_LAYOUT_H_
#define ARTHOOK_ART_LAYOUT_H_

#include <jni.h>

#include <cstddef>

namespace arthook {

struct ArtMethodLayout {
    size_t art_method_size = 0;
    size_t offset_access_flags = static_cast<size_t>(-1);
    size_t offset_entry_point_jni = static_cast<size_t>(-1);
    size_t offset_entry_point_quick_code = static_cast<size_t>(-1);

    void* jni_bridge_quick_entry = nullptr;
    void* jni_lookup_stub = nullptr;

    bool valid = false;
};

const ArtMethodLayout& Layout();

int ArtRuntimeGeneration();

bool DiscoverLayout(JNIEnv* env);

}

#endif
