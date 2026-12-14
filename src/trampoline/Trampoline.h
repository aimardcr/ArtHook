// SPDX-License-Identifier: Apache-2.0
//
// Per-arch trampolines: tiny executable thunks that jump to a target function
// pointer, packed into pooled RWX pages when permitted. A device that rejects
// RWX uses one page per trampoline, written first and then changed to RX.

#ifndef ARTHOOK_TRAMPOLINE_TRAMPOLINE_H_
#define ARTHOOK_TRAMPOLINE_TRAMPOLINE_H_

namespace arthook {

struct TrampolinePage {
    void* entry = nullptr;  // executable trampoline slot
};

// Returns an invalid handle (entry == nullptr) on failure.
TrampolinePage BuildTrampoline(void* target);

// No-op: pooled slots are never reclaimed (see Trampoline.cpp).
void FreeTrampoline(TrampolinePage page);

}  // namespace arthook

#endif  // ARTHOOK_TRAMPOLINE_TRAMPOLINE_H_
