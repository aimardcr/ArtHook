// SPDX-License-Identifier: Apache-2.0

#ifndef ARTHOOK_ELF_ELFRESOLVER_H_
#define ARTHOOK_ELF_ELFRESOLVER_H_

#include <cstddef>

namespace arthook {

void* ResolveLibartSymbol(const char* name);

void* ResolveLibartSymbolPrefix(const char* prefix);

void* ResolveLibartSymbolAny(const char* const* names, size_t count);

}

#endif
