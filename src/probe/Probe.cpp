// SPDX-License-Identifier: Apache-2.0
//
// Builds minimal static-native, instance-native, and static-Java DEX variants.
// Names are randomized per process (DEX layout requires fixed lengths).

#include "probe/Probe.h"

#include <fcntl.h>
#include <jni.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

#include "util/Log.h"

namespace arthook {

namespace {

// ---- Randomized class / method names ------------------------------------
// Lengths are fixed by the DEX layout below; content is random lowercase
// ASCII picked once per process.

struct ProbeNames {
    char pkg[8];          // 7 chars + nul
    char cls[6];          // 5 chars + nul
    char method[6];       // 5 chars + nul
    char descriptor[16];  // "L<pkg>/<cls>;" , 15 chars + nul
    char dotted[14];      // "<pkg>.<cls>"   , 13 chars + nul
};

void FillRandom(uint8_t* dst, size_t n) {
    int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t got = ::read(fd, dst, n);
        ::close(fd);
        if (got == static_cast<ssize_t>(n)) return;
    }
    // Fallback: hash time/clock/pid/stack-addr across the buffer (not crypto).
    uint64_t seed = (static_cast<uint64_t>(::time(nullptr)) ^ static_cast<uint64_t>(::clock())) +
                    static_cast<uint64_t>(::getpid()) * 0x9E3779B97F4A7C15ULL +
                    reinterpret_cast<uintptr_t>(&seed) * 0xD1B54A32D192ED03ULL;
    for (size_t i = 0; i < n; ++i) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        dst[i] = static_cast<uint8_t>(seed >> 56);
    }
}

const ProbeNames& probe_names() {
    static const ProbeNames n = [] {
        ProbeNames v{};
        uint8_t r[17];
        FillRandom(r, sizeof(r));
        // pkg[0] is constrained to 'a'..'i' so that the random class
        // descriptor "L<pkg>/<cls>;" sorts *before* "Ljava/lang/Object;"
        // in the dex string_ids table. Android's InMemoryDexClassLoader
        // verifier requires string_ids to be lexicographically ordered.
        v.pkg[0] = 'a' + (r[0] % 9);
        for (int i = 1; i < 7; ++i) v.pkg[i]    = 'a' + (r[i] % 26);
        for (int i = 0; i < 5; ++i) v.cls[i]    = 'a' + (r[7 + i] % 26);
        for (int i = 0; i < 5; ++i) v.method[i] = 'a' + (r[12 + i] % 26);
        std::snprintf(v.descriptor, sizeof(v.descriptor), "L%s/%s;", v.pkg, v.cls);
        std::snprintf(v.dotted,     sizeof(v.dotted),     "%s.%s",   v.pkg, v.cls);
        return v;
    }();
    return n;
}

// ---- SHA-1 (Steve Reid style, public domain) ----------------------------

#define SHA1_ROL(v, b) (((v) << (b)) | ((v) >> (32 - (b))))

void Sha1Transform(uint32_t state[5], const uint8_t buffer[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = static_cast<uint32_t>(buffer[i * 4]) << 24 |
               static_cast<uint32_t>(buffer[i * 4 + 1]) << 16 |
               static_cast<uint32_t>(buffer[i * 4 + 2]) << 8 |
               static_cast<uint32_t>(buffer[i * 4 + 3]);
    }
    for (int i = 16; i < 80; ++i) {
        w[i] = SHA1_ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDC;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6;
        }
        uint32_t t = SHA1_ROL(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = SHA1_ROL(b, 30);
        b = a;
        a = t;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

void Sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
    uint32_t state[5] = {
        0x67452301,
        0xEFCDAB89,
        0x98BADCFE,
        0x10325476,
        0xC3D2E1F0,
    };
    uint64_t bit_len = static_cast<uint64_t>(len) * 8;

    size_t pos = 0;
    while (pos + 64 <= len) {
        Sha1Transform(state, data + pos);
        pos += 64;
    }

    uint8_t tail[128] = {0};
    size_t rem = len - pos;
    std::memcpy(tail, data + pos, rem);
    tail[rem] = 0x80;
    size_t tail_size = (rem < 56) ? 64 : 128;
    for (int i = 0; i < 8; ++i) {
        tail[tail_size - 8 + i] = static_cast<uint8_t>(bit_len >> ((7 - i) * 8));
    }

    Sha1Transform(state, tail);
    if (tail_size == 128) Sha1Transform(state, tail + 64);

    for (int i = 0; i < 5; ++i) {
        out[i * 4] = static_cast<uint8_t>(state[i] >> 24);
        out[i * 4 + 1] = static_cast<uint8_t>(state[i] >> 16);
        out[i * 4 + 2] = static_cast<uint8_t>(state[i] >> 8);
        out[i * 4 + 3] = static_cast<uint8_t>(state[i]);
    }
}

uint32_t Adler32(const uint8_t* data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

// ---- DEX builder --------------------------------------------------------
//
// Hand-laid native DEX. Layout (offsets in hex):
//   0x000 header (0x70 bytes)
//   0x070 string_ids (4 * 4 = 16 bytes)
//   0x080 type_ids (3 * 4 = 12 bytes)
//   0x08C proto_ids (1 * 12 = 12 bytes)
//   0x098 method_ids (1 * 8 = 8 bytes)
//   0x0A0 class_defs (1 * 32 = 32 bytes)
//   0x0C0 string_data (4 items, 47 bytes total)
//   0x0EF class_data (8 bytes)
//   0x0F7 padding (1 byte to 4-align map_list)
//   0x0F8 map_list (4 + 9*12 = 112 bytes)
//   0x168 end
//
// The Java variant adds a 22-byte code_item at 0xF8, moves map_list to
// 0x110, and ends at 0x18C. Its method is public static int probe()I.

constexpr size_t kNativeDexSize = 0x168;
constexpr size_t kJavaDexSize = 0x18C;

enum class ProbeKind { kNativeStatic, kNativeInstance, kJavaStatic, kJavaCaller, kBackupPool };

void WriteU16(uint8_t* p, uint16_t v) {
    std::memcpy(p, &v, 2);
}
void WriteU32(uint8_t* p, uint32_t v) {
    std::memcpy(p, &v, 4);
}

std::vector<uint8_t> BuildProbeDex(ProbeKind kind) {
    const bool is_static = kind != ProbeKind::kNativeInstance;
    const bool is_java = kind == ProbeKind::kJavaStatic;
    const size_t dex_size = is_java ? kJavaDexSize : kNativeDexSize;
    const uint32_t map_off = is_java ? 0x110 : 0xF8;
    std::vector<uint8_t> d(dex_size, 0);

    // Magic
    std::memcpy(d.data(), "dex\n035\0", 8);
    // d[8..11] = checksum (filled later)
    // d[12..31] = signature (filled later)

    // Header fields starting at 0x20
    WriteU32(&d[0x20], static_cast<uint32_t>(dex_size));  // file_size
    WriteU32(&d[0x24], 0x70);        // header_size
    WriteU32(&d[0x28], 0x12345678);  // endian_tag (little-endian)
    WriteU32(&d[0x2C], 0);           // link_size
    WriteU32(&d[0x30], 0);           // link_off
    WriteU32(&d[0x34], map_off);
    WriteU32(&d[0x38], 4);           // string_ids_size
    WriteU32(&d[0x3C], 0x70);        // string_ids_off
    WriteU32(&d[0x40], 3);           // type_ids_size
    WriteU32(&d[0x44], 0x80);        // type_ids_off
    WriteU32(&d[0x48], 1);           // proto_ids_size
    WriteU32(&d[0x4C], 0x8C);        // proto_ids_off
    WriteU32(&d[0x50], 0);           // field_ids_size
    WriteU32(&d[0x54], 0);           // field_ids_off
    WriteU32(&d[0x58], 1);           // method_ids_size
    WriteU32(&d[0x5C], 0x98);        // method_ids_off
    WriteU32(&d[0x60], 1);           // class_defs_size
    WriteU32(&d[0x64], 0xA0);        // class_defs_off
    WriteU32(&d[0x68], static_cast<uint32_t>(dex_size - 0xC0));  // data_size
    WriteU32(&d[0x6C], 0xC0);        // data_off

    // String IDs (4 entries, each is an offset into string_data)
    WriteU32(&d[0x70], is_java ? 0xE5 : 0xC0);
    WriteU32(&d[0x74], is_java ? 0xC0 : 0xD1);
    WriteU32(&d[0x78], is_java ? 0xD1 : 0xE5);
    WriteU32(&d[0x7C], 0xE8);  // "probe"

    // The Java variant's "I" sorts before class descriptors in string_ids.
    WriteU32(&d[0x80], 0);
    WriteU32(&d[0x84], 1);
    WriteU32(&d[0x88], 2);

    // Proto IDs (1 entry: shorty, return, params_off)
    WriteU32(&d[0x8C], is_java ? 0 : 2);  // shorty_idx
    WriteU32(&d[0x90], is_java ? 0 : 2);  // return_type_idx
    WriteU32(&d[0x94], 0);  // parameters_off → none

    // Method IDs (1 entry: class_idx u16, proto_idx u16, name_idx u32)
    WriteU16(&d[0x98], is_java ? 1 : 0);  // class_idx
    WriteU16(&d[0x9A], 0);  // proto_idx → ()V or ()I
    WriteU32(&d[0x9C], 3);  // name_idx → "probe"

    // Class Defs (1 entry, 32 bytes)
    WriteU32(&d[0xA0], is_java ? 1 : 0);  // class_idx
    WriteU32(&d[0xA4], 0x0001);      // access_flags = ACC_PUBLIC
    WriteU32(&d[0xA8], is_java ? 2 : 1);  // superclass_idx
    WriteU32(&d[0xAC], 0);           // interfaces_off
    WriteU32(&d[0xB0], 0xFFFFFFFF);  // source_file_idx → NO_INDEX
    WriteU32(&d[0xB4], 0);           // annotations_off
    WriteU32(&d[0xB8], 0xEF);        // class_data_off
    WriteU32(&d[0xBC], 0);           // static_values_off

    // String data items (uleb128 utf16_len + MUTF-8 + NUL). Class
    // descriptor and method name are the randomized versions; lengths
    // (15 / 5) match the DEX layout this hand-laid table was built for.
    d[0xC0] = 15;
    std::memcpy(&d[0xC1], probe_names().descriptor, 15);
    // d[0xC0 + 16] = 0 already
    d[0xD1] = 18;
    std::memcpy(&d[0xD2], "Ljava/lang/Object;", 18);
    d[0xE5] = 1;
    d[0xE6] = is_java ? 'I' : 'V';
    d[0xE8] = 5;
    std::memcpy(&d[0xE9], probe_names().method, 5);

    // Class data at 0xEF (uleb128 fields)
    d[0xEF] = 0;  // static_fields_size
    d[0xF0] = 0;  // instance_fields_size
    d[0xF1] = is_static ? 1 : 0;  // direct_methods_size
    d[0xF2] = is_static ? 0 : 1;  // virtual_methods_size
    // Encoded method (direct for static, virtual for instance):
    d[0xF3] = 0;     // method_idx_diff = 0
    if (is_java) {
        d[0xF4] = 0x09;  // public static
        d[0xF5] = 0xF8;  // code_off = 0xF8 (uleb128)
        d[0xF6] = 0x01;
    } else {
        d[0xF4] = is_static ? 0x89 : 0x81;  // public native, plus static
        d[0xF5] = 0x02;
        d[0xF6] = 0;  // code_off = 0 (native, no code)
    }
    // d[0xF7] = 0 (padding)

    if (is_java) {
        WriteU16(&d[0xF8], 1);        // registers_size
        WriteU16(&d[0xFA], 0);        // ins_size
        WriteU16(&d[0xFC], 0);        // outs_size
        WriteU16(&d[0xFE], 0);        // tries_size
        WriteU32(&d[0x100], 0);       // debug_info_off
        WriteU32(&d[0x104], 3);       // insns_size in 16-bit code units
        WriteU16(&d[0x108], 0x0013);  // const/16 v0, #42
        WriteU16(&d[0x10A], 42);
        WriteU16(&d[0x10C], 0x000F);  // return v0
    }

    // Map list: 9 native entries, or 10 with the Java code_item.
    WriteU32(&d[map_off], is_java ? 10 : 9);
    auto map = [&](size_t entry_idx, uint16_t type, uint32_t size, uint32_t off) {
        size_t p = map_off + 4 + entry_idx * 12;
        WriteU16(&d[p], type);
        WriteU16(&d[p + 2], 0);
        WriteU32(&d[p + 4], size);
        WriteU32(&d[p + 8], off);
    };
    map(0, 0x0000, 1, 0x00);  // HEADER_ITEM
    map(1, 0x0001, 4, 0x70);  // STRING_ID_ITEM
    map(2, 0x0002, 3, 0x80);  // TYPE_ID_ITEM
    map(3, 0x0003, 1, 0x8C);  // PROTO_ID_ITEM
    map(4, 0x0005, 1, 0x98);  // METHOD_ID_ITEM
    map(5, 0x0006, 1, 0xA0);  // CLASS_DEF_ITEM
    map(6, 0x2002, 4, 0xC0);  // STRING_DATA_ITEM
    map(7, 0x2000, 1, 0xEF);  // CLASS_DATA_ITEM
    if (is_java) map(8, 0x2001, 1, 0xF8);  // CODE_ITEM
    map(is_java ? 9 : 8, 0x1000, 1, map_off);  // MAP_LIST

    // Signature = SHA-1 of bytes [32, end)
    Sha1(d.data() + 32, dex_size - 32, &d[12]);

    // Checksum = Adler-32 of bytes [12, end) (signature + everything after)
    uint32_t cs = Adler32(d.data() + 12, dex_size - 12);
    WriteU32(&d[8], cs);

    return d;
}

std::vector<uint8_t> BuildJavaCallerProbeDex() {
    // Two public static ()I methods: randomized target returns 42, and
    // zzzzzz invokes it via DEX bytecode. The extra call catches runtimes
    // that honor a quick redirect from JNI but interpret Java call sites.
    constexpr uint32_t string_ids_off = 0x70;
    constexpr uint32_t type_ids_off = 0x84;
    constexpr uint32_t proto_ids_off = 0x90;
    constexpr uint32_t method_ids_off = 0x9C;
    constexpr uint32_t class_defs_off = 0xAC;
    constexpr uint32_t data_off = 0xCC;
    std::vector<uint8_t> d(data_off, 0);
    auto append_string = [&](const char* value, uint8_t len) {
        uint32_t off = static_cast<uint32_t>(d.size());
        d.push_back(len);
        d.insert(d.end(), value, value + len);
        d.push_back(0);
        return off;
    };
    const uint32_t offsets[5] = {
        append_string("I", 1),
        append_string(probe_names().descriptor, 15),
        append_string("Ljava/lang/Object;", 18),
        append_string(probe_names().method, 5),
        append_string("zzzzzz", 6),
    };
    for (unsigned i = 0; i < 5; ++i) WriteU32(&d[string_ids_off + i * 4], offsets[i]);
    WriteU32(&d[type_ids_off], 0);      // I
    WriteU32(&d[type_ids_off + 4], 1);  // randomized class
    WriteU32(&d[type_ids_off + 8], 2);  // Object
    WriteU32(&d[proto_ids_off], 0);     // shorty I
    WriteU32(&d[proto_ids_off + 4], 0); // return I
    for (unsigned i = 0; i < 2; ++i) {
        const uint32_t off = method_ids_off + i * 8;
        WriteU16(&d[off], 1);           // randomized class
        WriteU16(&d[off + 2], 0);       // ()I
        WriteU32(&d[off + 4], 3 + i);   // target, then caller
    }
    WriteU32(&d[class_defs_off], 1);
    WriteU32(&d[class_defs_off + 4], 1);          // public
    WriteU32(&d[class_defs_off + 8], 2);          // Object superclass
    WriteU32(&d[class_defs_off + 16], 0xFFFFFFFF); // no source file

    const uint32_t class_data_off = static_cast<uint32_t>(d.size());
    const uint32_t target_code_off = (class_data_off + 12u + 3u) & ~3u;
    const uint32_t caller_code_off = (target_code_off + 22u + 3u) & ~3u;
    if (caller_code_off >= 16384) return {};
    d.insert(d.end(), {0, 0, 2, 0});  // no fields, two direct methods
    auto append_method = [&](uint8_t index_delta, uint32_t code_off) {
        d.push_back(index_delta);
        d.push_back(0x09);  // public static
        d.push_back(static_cast<uint8_t>((code_off & 0x7Fu) | 0x80u));
        d.push_back(static_cast<uint8_t>(code_off >> 7));
    };
    append_method(0, target_code_off);
    append_method(1, caller_code_off);
    d.resize(caller_code_off + 26u, 0);
    WriteU16(&d[target_code_off], 1);         // registers_size
    WriteU32(&d[target_code_off + 12], 3);    // insns_size
    WriteU16(&d[target_code_off + 16], 0x0013); // const/16 v0, 42
    WriteU16(&d[target_code_off + 18], 42);
    WriteU16(&d[target_code_off + 20], 0x000F); // return v0
    WriteU16(&d[caller_code_off], 1);           // registers_size
    WriteU32(&d[caller_code_off + 12], 5);      // insns_size
    WriteU16(&d[caller_code_off + 16], 0x0071); // invoke-static {}, method@0
    WriteU16(&d[caller_code_off + 18], 0);
    WriteU16(&d[caller_code_off + 20], 0);
    WriteU16(&d[caller_code_off + 22], 0x000A); // move-result v0
    WriteU16(&d[caller_code_off + 24], 0x000F); // return v0
    while (d.size() % 4) d.push_back(0);
    const uint32_t map_off = static_cast<uint32_t>(d.size());
    d.resize(map_off + 4 + 10 * 12, 0);
    WriteU32(&d[map_off], 10);
    auto map = [&](uint32_t i, uint16_t type, uint32_t count, uint32_t off) {
        const uint32_t p = map_off + 4 + i * 12;
        WriteU16(&d[p], type);
        WriteU32(&d[p + 4], count);
        WriteU32(&d[p + 8], off);
    };
    map(0, 0x0000, 1, 0);
    map(1, 0x0001, 5, string_ids_off);
    map(2, 0x0002, 3, type_ids_off);
    map(3, 0x0003, 1, proto_ids_off);
    map(4, 0x0005, 2, method_ids_off);
    map(5, 0x0006, 1, class_defs_off);
    map(6, 0x2002, 5, data_off);
    map(7, 0x2000, 1, class_data_off);
    map(8, 0x2001, 2, target_code_off);
    map(9, 0x1000, 1, map_off);

    std::memcpy(d.data(), "dex\n035\0", 8);
    WriteU32(&d[0x20], static_cast<uint32_t>(d.size()));
    WriteU32(&d[0x24], 0x70);
    WriteU32(&d[0x28], 0x12345678);
    WriteU32(&d[0x34], map_off);
    WriteU32(&d[0x38], 5);
    WriteU32(&d[0x3C], string_ids_off);
    WriteU32(&d[0x40], 3);
    WriteU32(&d[0x44], type_ids_off);
    WriteU32(&d[0x48], 1);
    WriteU32(&d[0x4C], proto_ids_off);
    WriteU32(&d[0x58], 2);
    WriteU32(&d[0x5C], method_ids_off);
    WriteU32(&d[0x60], 1);
    WriteU32(&d[0x64], class_defs_off);
    WriteU32(&d[0x68], static_cast<uint32_t>(d.size()) - data_off);
    WriteU32(&d[0x6C], data_off);
    WriteU32(&d[class_defs_off + 24], class_data_off);
    Sha1(d.data() + 32, d.size() - 32, &d[12]);
    WriteU32(&d[8], Adler32(d.data() + 12, d.size() - 12));
    return d;
}

std::vector<uint8_t> BuildBackupPoolDex() {
    constexpr uint32_t count = Probe::kBackupPoolSize;
    constexpr uint32_t strings = count + 3;  // class, Object, V, methods
    constexpr uint32_t string_ids_off = 0x70;
    constexpr uint32_t type_ids_off = string_ids_off + strings * 4;
    constexpr uint32_t proto_ids_off = type_ids_off + 3 * 4;
    constexpr uint32_t method_ids_off = proto_ids_off + 12;
    constexpr uint32_t class_defs_off = method_ids_off + count * 8;
    constexpr uint32_t data_off = class_defs_off + 32;
    std::vector<uint8_t> d(data_off, 0);

    auto append_string = [&](const char* value, uint8_t len) {
        uint32_t offset = static_cast<uint32_t>(d.size());
        d.push_back(len);  // All strings are short ASCII, so this is uleb128.
        d.insert(d.end(), value, value + len);
        d.push_back(0);
        return offset;
    };
    uint32_t offset = append_string(probe_names().descriptor, 15);
    WriteU32(&d[string_ids_off], offset);
    offset = append_string("Ljava/lang/Object;", 18);
    WriteU32(&d[string_ids_off + 4], offset);
    offset = append_string("V", 1);
    WriteU32(&d[string_ids_off + 8], offset);
    for (uint32_t i = 0; i < count; ++i) {
        char name[6];
        Probe::BackupPoolMethodName(i, name);
        offset = append_string(name, 5);
        WriteU32(&d[string_ids_off + (i + 3) * 4], offset);
        const uint32_t method = method_ids_off + i * 8;
        WriteU16(&d[method], 0);
        WriteU16(&d[method + 2], 0);
        WriteU32(&d[method + 4], i + 3);
    }
    const uint32_t class_data_off = static_cast<uint32_t>(d.size());
    // Instance methods do not initialize the holder during JNI lookup. On
    // ARM, initialization can enqueue a delayed trampoline fixup that scans
    // the method array after a slot has become a backup for another class.
    d.insert(d.end(), {0, 0, 0, 0x80, 0x02});  // 256 virtual methods.
    for (uint32_t i = 0; i < count; ++i) {
        d.insert(d.end(), {static_cast<uint8_t>(i == 0 ? 0 : 1),
                           0x81, 0x02, 0});  // public native, no code.
    }
    while (d.size() % 4) d.push_back(0);
    const uint32_t map_off = static_cast<uint32_t>(d.size());
    d.resize(map_off + 4 + 9 * 12, 0);
    WriteU32(&d[map_off], 9);
    auto map = [&](uint32_t i, uint16_t type, uint32_t size, uint32_t off) {
        uint32_t p = map_off + 4 + i * 12;
        WriteU16(&d[p], type);
        WriteU32(&d[p + 4], size);
        WriteU32(&d[p + 8], off);
    };
    map(0, 0x0000, 1, 0);
    map(1, 0x0001, strings, string_ids_off);
    map(2, 0x0002, 3, type_ids_off);
    map(3, 0x0003, 1, proto_ids_off);
    map(4, 0x0005, count, method_ids_off);
    map(5, 0x0006, 1, class_defs_off);
    map(6, 0x2002, strings, data_off);
    map(7, 0x2000, 1, class_data_off);
    map(8, 0x1000, 1, map_off);

    std::memcpy(d.data(), "dex\n035\0", 8);
    WriteU32(&d[0x20], static_cast<uint32_t>(d.size()));
    WriteU32(&d[0x24], 0x70);
    WriteU32(&d[0x28], 0x12345678);
    WriteU32(&d[0x34], map_off);
    WriteU32(&d[0x38], strings);
    WriteU32(&d[0x3c], string_ids_off);
    WriteU32(&d[0x40], 3);
    WriteU32(&d[0x44], type_ids_off);
    WriteU32(&d[0x48], 1);
    WriteU32(&d[0x4c], proto_ids_off);
    WriteU32(&d[0x58], count);
    WriteU32(&d[0x5c], method_ids_off);
    WriteU32(&d[0x60], 1);
    WriteU32(&d[0x64], class_defs_off);
    WriteU32(&d[0x68], static_cast<uint32_t>(d.size()) - data_off);
    WriteU32(&d[0x6c], data_off);
    WriteU32(&d[type_ids_off], 0);
    WriteU32(&d[type_ids_off + 4], 1);
    WriteU32(&d[type_ids_off + 8], 2);
    WriteU32(&d[proto_ids_off], 2);
    WriteU32(&d[proto_ids_off + 4], 2);
    WriteU32(&d[class_defs_off], 0);
    WriteU32(&d[class_defs_off + 4], 1);  // public class
    WriteU32(&d[class_defs_off + 8], 1);  // Object superclass
    WriteU32(&d[class_defs_off + 16], 0xffffffff);
    WriteU32(&d[class_defs_off + 24], class_data_off);
    Sha1(d.data() + 32, d.size() - 32, &d[12]);
    WriteU32(&d[8], Adler32(d.data() + 12, d.size() - 12));
    return d;
}

// ---- Class loading helpers ----------------------------------------------

jclass FindClassChecked(JNIEnv* env, const char* name) {
    jclass c = env->FindClass(name);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    return c;
}

jobject GetSystemClassLoader(JNIEnv* env) {
    jclass cl_cls = FindClassChecked(env, "java/lang/ClassLoader");
    if (!cl_cls) return nullptr;
    jmethodID m =
        env->GetStaticMethodID(cl_cls, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
    if (!m) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cl_cls);
        return nullptr;
    }
    jobject loader = env->CallStaticObjectMethod(cl_cls, m);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        loader = nullptr;
    }
    env->DeleteLocalRef(cl_cls);
    return loader;
}

// Load the probe class from a freshly-built dex. Returns the probe class
// as a local ref on success (caller must DeleteLocalRef), nullptr on
// failure. The dex bytes must stay alive for the lifetime of the
// classloader, we keep `dex_storage` as a static so the ByteBuffer it
// backs doesn't get freed (only relevant on the direct-buffer path).
jclass LoadProbeClass(JNIEnv* env, ProbeKind kind) {
    static std::vector<uint8_t> static_dex = BuildProbeDex(ProbeKind::kNativeStatic);
    static std::vector<uint8_t> instance_dex = BuildProbeDex(ProbeKind::kNativeInstance);
    static std::vector<uint8_t> java_dex = BuildProbeDex(ProbeKind::kJavaStatic);
    static std::vector<uint8_t> caller_dex = BuildJavaCallerProbeDex();
    static std::vector<uint8_t> backup_dex = BuildBackupPoolDex();
    const std::vector<uint8_t>& dex_storage =
        kind == ProbeKind::kNativeStatic ? static_dex :
        kind == ProbeKind::kNativeInstance ? instance_dex :
        kind == ProbeKind::kJavaStatic ? java_dex :
        kind == ProbeKind::kJavaCaller ? caller_dex : backup_dex;

    auto dumpException = [&](const char* where) {
        if (env->ExceptionCheck()) {
            LOGE("Probe: %s threw, describing:", where);
            env->ExceptionDescribe();  // prints stack trace to logcat
            env->ExceptionClear();
        } else {
            LOGE("Probe: %s returned null without exception", where);
        }
    };

    // Strip MTE/pointer-auth tag (some Android 14+ reject tagged ptrs here).
    uintptr_t addr = reinterpret_cast<uintptr_t>(dex_storage.data());
    addr &= 0x00ffffffffffffffULL;

    // Preferred: direct ByteBuffer wrapping native memory, zero-copy.
    jobject buf = env->NewDirectByteBuffer(reinterpret_cast<void*>(addr),
                                           static_cast<jlong>(dex_storage.size()));
    if (env->ExceptionCheck()) {
        LOGE("Probe: NewDirectByteBuffer threw,");
        env->ExceptionDescribe();
        env->ExceptionClear();
        buf = nullptr;
    }

    // Fallback: copy into a Java byte[] and wrap via ByteBuffer.wrap.
    if (!buf) {
        LOGI("Probe: trying ByteBuffer.wrap fallback");
        jbyteArray ba = env->NewByteArray(static_cast<jsize>(dex_storage.size()));
        if (!ba || env->ExceptionCheck()) {
            dumpException("NewByteArray");
            return nullptr;
        }

        env->SetByteArrayRegion(ba,
                                0,
                                static_cast<jsize>(dex_storage.size()),
                                reinterpret_cast<const jbyte*>(dex_storage.data()));
        if (env->ExceptionCheck()) {
            dumpException("SetByteArrayRegion");
            env->DeleteLocalRef(ba);
            return nullptr;
        }

        jclass bbCls = env->FindClass("java/nio/ByteBuffer");
        if (!bbCls) {
            dumpException("FindClass(ByteBuffer)");
            env->DeleteLocalRef(ba);
            return nullptr;
        }

        jmethodID wrap = env->GetStaticMethodID(bbCls, "wrap", "([B)Ljava/nio/ByteBuffer;");
        if (!wrap) {
            dumpException("GetStaticMethodID(wrap)");
            env->DeleteLocalRef(bbCls);
            env->DeleteLocalRef(ba);
            return nullptr;
        }

        buf = env->CallStaticObjectMethod(bbCls, wrap, ba);
        if (!buf || env->ExceptionCheck()) {
            dumpException("CallStaticObjectMethod(wrap)");
            env->DeleteLocalRef(bbCls);
            env->DeleteLocalRef(ba);
            return nullptr;
        }
        env->DeleteLocalRef(bbCls);
        env->DeleteLocalRef(ba);
        LOGI("Probe: ByteBuffer.wrap fallback succeeded");
    }

    jclass loader_cls = FindClassChecked(env, "dalvik/system/InMemoryDexClassLoader");
    if (!loader_cls) {
        env->DeleteLocalRef(buf);
        return nullptr;
    }
    jmethodID ctor =
        env->GetMethodID(loader_cls, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    if (!ctor) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(loader_cls);
        env->DeleteLocalRef(buf);
        return nullptr;
    }

    jobject parent = GetSystemClassLoader(env);
    jobject loader = env->NewObject(loader_cls, ctor, buf, parent);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        loader = nullptr;
    }
    env->DeleteLocalRef(loader_cls);
    env->DeleteLocalRef(buf);
    if (parent) env->DeleteLocalRef(parent);
    if (!loader) {
        LOGE("Probe: InMemoryDexClassLoader ctor failed (probe dex rejected?)");
        return nullptr;
    }

    jclass cl_cls = FindClassChecked(env, "java/lang/ClassLoader");
    if (!cl_cls) {
        env->DeleteLocalRef(loader);
        return nullptr;
    }
    jmethodID loadClass =
        env->GetMethodID(cl_cls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring name = loadClass ? env->NewStringUTF(probe_names().dotted) : nullptr;
    if (!loadClass || !name) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cl_cls);
        env->DeleteLocalRef(loader);
        return nullptr;
    }
    LOGI("Probe: loadClass(\"%s\")", probe_names().dotted);
    jobject clazz_obj = env->CallObjectMethod(loader, loadClass, name);
    if (env->ExceptionCheck()) {
        LOGE("Probe: loadClass threw,");
        env->ExceptionDescribe();
        env->ExceptionClear();
        clazz_obj = nullptr;
    }
    env->DeleteLocalRef(cl_cls);
    env->DeleteLocalRef(name);
    env->DeleteLocalRef(loader);
    if (!clazz_obj) {
        LOGE("Probe: loadClass failed");
        return nullptr;
    }
    return static_cast<jclass>(clazz_obj);
}

}  // namespace

jclass Probe::LoadClass(JNIEnv* env) {
    return env ? LoadProbeClass(env, ProbeKind::kNativeStatic) : nullptr;
}

jclass Probe::LoadInstanceClass(JNIEnv* env) {
    return env ? LoadProbeClass(env, ProbeKind::kNativeInstance) : nullptr;
}

jclass Probe::LoadJavaClass(JNIEnv* env) {
    return env ? LoadProbeClass(env, ProbeKind::kJavaStatic) : nullptr;
}

jclass Probe::LoadJavaCallerClass(JNIEnv* env) {
    return env ? LoadProbeClass(env, ProbeKind::kJavaCaller) : nullptr;
}

jclass Probe::LoadBackupPoolClass(JNIEnv* env) {
    return env ? LoadProbeClass(env, ProbeKind::kBackupPool) : nullptr;
}

void Probe::BackupPoolMethodName(unsigned index, char out[6]) {
    std::snprintf(out, 6, "m%04u", index);
}

const char* Probe::MethodName() {
    return probe_names().method;
}

const char* Probe::CallerMethodName() {
    return "zzzzzz";
}

}  // namespace arthook
