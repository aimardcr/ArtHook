// SPDX-License-Identifier: Apache-2.0
#include "trampoline/Trampoline.h"

#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>
#include <mutex>

#include "util/Log.h"
#include "util/Memory.h"

extern "C" {
#if defined(__aarch64__)
extern const unsigned char arthook_tramp_arm64_template[];
extern const unsigned char arthook_tramp_arm64_template_end[];
#elif defined(__arm__)
extern const unsigned char arthook_tramp_arm_template[];
extern const unsigned char arthook_tramp_arm_template_end[];
#elif defined(__x86_64__)
extern const unsigned char arthook_tramp_x86_64_template[];
extern const unsigned char arthook_tramp_x86_64_template_end[];
#elif defined(__i386__)
extern const unsigned char arthook_tramp_x86_template[];
extern const unsigned char arthook_tramp_x86_template_end[];
#endif
}

namespace arthook {

namespace {

#if defined(__aarch64__)
constexpr size_t kPatchOffset = 8;
constexpr bool kPatchIs64 = true;
#elif defined(__arm__)
constexpr size_t kPatchOffset = 8;
constexpr bool kPatchIs64 = false;
#elif defined(__x86_64__)
constexpr size_t kPatchOffset = 6;
constexpr bool kPatchIs64 = true;
#elif defined(__i386__)
constexpr size_t kPatchOffset = 1;
constexpr bool kPatchIs64 = false;
#else
#error "Unsupported architecture for ArtHook trampoline"
#endif

const unsigned char* TemplateBegin() {
#if defined(__aarch64__)
    return arthook_tramp_arm64_template;
#elif defined(__arm__)
    return arthook_tramp_arm_template;
#elif defined(__x86_64__)
    return arthook_tramp_x86_64_template;
#elif defined(__i386__)
    return arthook_tramp_x86_template;
#endif
}

const unsigned char* TemplateEnd() {
#if defined(__aarch64__)
    return arthook_tramp_arm64_template_end;
#elif defined(__arm__)
    return arthook_tramp_arm_template_end;
#elif defined(__x86_64__)
    return arthook_tramp_x86_64_template_end;
#elif defined(__i386__)
    return arthook_tramp_x86_template_end;
#endif
}

size_t TemplateSize() {
    return static_cast<size_t>(TemplateEnd() - TemplateBegin());
}

size_t PageSize() {
    long ps = sysconf(_SC_PAGESIZE);
    return ps > 0 ? static_cast<size_t>(ps) : 4096;
}

// 16-byte aligned slots (keeps the arm64 8-byte literal aligned).
size_t SlotSize() {
    return (TemplateSize() + 15u) & ~size_t(15);
}

void WriteTrampoline(uint8_t* slot, void* target, size_t size) {
    std::memcpy(slot, TemplateBegin(), size);
    if (kPatchIs64) {
        uint64_t value = reinterpret_cast<uint64_t>(target);
        std::memcpy(slot + kPatchOffset, &value, sizeof(value));
    } else {
        uint32_t value = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(target));
        std::memcpy(slot + kPatchOffset, &value, sizeof(value));
    }
    __builtin___clear_cache(reinterpret_cast<char*>(slot),
                            reinterpret_cast<char*>(slot) + size);
}

TrampolinePage BuildReadThenExecute(void* target, size_t page, size_t size) {
    void* mem = ::mmap(nullptr, page, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        LOGE("trampoline: writable mmap failed (%d)", errno);
        return {};
    }
    auto* slot = static_cast<uint8_t*>(mem);
    WriteTrampoline(slot, target, size);
    if (::mprotect(mem, page, PROT_READ | PROT_EXEC) != 0) {
        LOGE("trampoline: executable mprotect failed (%d)", errno);
        ::munmap(mem, page);
        return {};
    }
    return {slot};
}

// Slots packed into RWX pages; a page stays writable while it has free slots,
// so W and X coexist while earlier slots execute (allowed via execmem).
std::mutex g_pool_mu;
uint8_t* g_page = nullptr;
size_t g_page_size = 0;
size_t g_page_off = 0;
uint8_t* g_redirect_page = nullptr;
size_t g_redirect_off = 0;

TrampolinePage InstallRedirectCode(const void* code, size_t size) {
    const size_t page = PageSize();
    const size_t slot = (size + 15u) & ~size_t(15);
    if (!size || slot > page) return {};

#if !defined(ARTHOOK_FORCE_RX_TRAMPOLINE)
    {
        std::lock_guard<std::mutex> lk(g_pool_mu);
        if (!g_redirect_page || g_redirect_off + slot > page) {
            if (g_redirect_page) ::mprotect(g_redirect_page, page, PROT_READ | PROT_EXEC);
            void* mem = ::mmap(nullptr, page, PROT_READ | PROT_WRITE | PROT_EXEC,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            g_redirect_page = mem == MAP_FAILED ? nullptr : static_cast<uint8_t*>(mem);
            g_redirect_off = 0;
        }
        if (g_redirect_page) {
            uint8_t* entry = g_redirect_page + g_redirect_off;
            g_redirect_off += slot;
            std::memcpy(entry, code, size);
            __builtin___clear_cache(reinterpret_cast<char*>(entry),
                                    reinterpret_cast<char*>(entry) + size);
            return {entry};
        }
    }
#endif

    void* mem = ::mmap(nullptr, page, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) return {};
    std::memcpy(mem, code, size);
    __builtin___clear_cache(static_cast<char*>(mem), static_cast<char*>(mem) + size);
    if (::mprotect(mem, page, PROT_READ | PROT_EXEC) != 0) {
        ::munmap(mem, page);
        return {};
    }
    return {mem};
}

}  // namespace

TrampolinePage BuildTrampoline(void* target) {
    const size_t page = PageSize();
    const size_t tsize = TemplateSize();
    const size_t slot = SlotSize();
    if (tsize == 0 || slot == 0 || slot > page) {
        LOGE("trampoline: bad template size %zu", tsize);
        return {};
    }

#if defined(ARTHOOK_FORCE_RX_TRAMPOLINE)
    return BuildReadThenExecute(target, page, tsize);
#endif

    std::lock_guard<std::mutex> lk(g_pool_mu);

    if (!g_page || g_page_off + slot > g_page_size) {
        // Full page needs no more writes: best-effort drop W (RWX -> RX), safe
        // while slots execute. If the platform forbids it, stay RWX silently.
        if (g_page) ::mprotect(g_page, g_page_size, PROT_READ | PROT_EXEC);

        void* mem = ::mmap(nullptr, page, PROT_READ | PROT_WRITE | PROT_EXEC,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED) {
            // Some ART builds permit executable mappings but reject pages that
            // are writable and executable at the same time.
            return BuildReadThenExecute(target, page, tsize);
        }
        g_page = static_cast<uint8_t*>(mem);
        g_page_size = page;
        g_page_off = 0;
    }

    uint8_t* s = g_page + g_page_off;
    g_page_off += slot;

    // Written under the lock so a concurrent fill can't downgrade the page first.
    WriteTrampoline(s, target, tsize);

    TrampolinePage out;
    out.entry = s;
    return out;
}

TrampolinePage BuildMethodRedirect(void* proxy, size_t quick_entry_offset) {
#if defined(__x86_64__) || defined(__i386__) || defined(__aarch64__) || defined(__arm__)
    if (!proxy) return {};
#if defined(__x86_64__)
    if (quick_entry_offset > INT32_MAX) return {};
    // ART quick x86_64 passes ArtMethod* in rdi. Change only that register;
    // argument registers and the caller's stack remain intact.
    uint8_t code[] = {0x48, 0xbf, 0, 0, 0, 0, 0, 0, 0, 0,
                      0xff, 0xa7, 0, 0, 0, 0};
    const uint64_t method = reinterpret_cast<uint64_t>(proxy);
    const int32_t displacement = static_cast<int32_t>(quick_entry_offset);
    std::memcpy(code + 2, &method, sizeof(method));
    std::memcpy(code + 12, &displacement, sizeof(displacement));
#elif defined(__i386__)
    if (quick_entry_offset > INT32_MAX) return {};
    // On ART x86 the current ArtMethod is in eax.
    uint8_t code[] = {0xb8, 0, 0, 0, 0, 0xff, 0xa0, 0, 0, 0, 0};
    const uint32_t method = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(proxy));
    const int32_t displacement = static_cast<int32_t>(quick_entry_offset);
    std::memcpy(code + 1, &method, sizeof(method));
    std::memcpy(code + 7, &displacement, sizeof(displacement));
#elif defined(__aarch64__)
    if (quick_entry_offset % 8 || quick_entry_offset > 32760) {
        return {};
    }
    uint32_t code[5] = {0x58000060u,  // ldr x0, literal at +12
                        0xf9400010u | (static_cast<uint32_t>(quick_entry_offset / 8) << 10),
                        0xd61f0200u,  // br x16
                        0, 0};
    const uint64_t method = reinterpret_cast<uint64_t>(proxy);
    std::memcpy(reinterpret_cast<uint8_t*>(code) + 12, &method, sizeof(method));
#elif defined(__arm__)
    if (quick_entry_offset > 4095) return {};
    uint32_t code[4] = {0xe59f0004u,  // ldr r0, literal at +12
                        0xe590c000u | static_cast<uint32_t>(quick_entry_offset),
                        0xe12fff1cu,  // bx ip
                        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(proxy))};
#endif
    return InstallRedirectCode(code, sizeof(code));
#else
    (void)proxy;
    (void)quick_entry_offset;
    return {};
#endif
}

void FreeTrampoline(TrampolinePage) {
    // No-op: pooled slots can't be unmapped individually, and lock-free
    // invocation means a slot may still execute after Unhook, so we never
    // reclaim one (install-failure rollback leaks one slot, rare).
}

}  // namespace arthook
