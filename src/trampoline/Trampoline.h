// SPDX-License-Identifier: Apache-2.0

#ifndef ARTHOOK_TRAMPOLINE_TRAMPOLINE_H_
#define ARTHOOK_TRAMPOLINE_TRAMPOLINE_H_

#include <cstddef>

namespace arthook {

struct TrampolinePage {
    void* entry = nullptr;
};

TrampolinePage BuildTrampoline(void* target);

TrampolinePage BuildMethodRedirect(void* proxy, size_t quick_entry_offset);

void FreeTrampoline(TrampolinePage page);

}

#endif
