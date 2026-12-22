// SPDX-License-Identifier: GPL-2.0-or-later
// On-device game preparation: PS4 SELF/PRX parsing + BBPROBE5 image linking.
// C++ port of SotC-PC scripts/prepare.py + scripts/link_modules.py + scripts/content_profile.py

#include "link_modules.h"
#include "boot_image.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <fstream>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <functional>
#include <android/log.h>

#define LOG_TAG "SotC-Prep"
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace sotc::loader {

namespace fs = std::filesystem;

// ---------- SHA-1 (FIPS 180-1) and SHA-256 (FIPS 180-2), self-contained ----------
// The Android NDK ships no OpenSSL headers; these two digests are all the port needs
// (the NID hash of prepare.py and the module fingerprint of link.json).

namespace sha {

struct Sha1 {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    uint64_t length = 0;
    uint8_t buffer[64] = {};
    size_t buffered = 0;

    static uint32_t Rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

    void Block(const uint8_t* p) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) |
                   (uint32_t(p[i * 4 + 2]) << 8) | uint32_t(p[i * 4 + 3]);
        for (int i = 16; i < 80; ++i) w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            const uint32_t t = Rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = Rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    void Update(const uint8_t* data, size_t size) {
        length += size;
        while (size) {
            const size_t take = std::min(size, 64 - buffered);
            std::memcpy(buffer + buffered, data, take);
            buffered += take;
            data += take;
            size -= take;
            if (buffered == 64) { Block(buffer); buffered = 0; }
        }
    }

    void Final(uint8_t out[20]) {
        const uint64_t bits = length * 8;
        const uint8_t pad = 0x80;
        Update(&pad, 1);
        const uint8_t zero = 0;
        while (buffered != 56) Update(&zero, 1);
        uint8_t tail[8];
        for (int i = 0; i < 8; ++i) tail[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
        length -= 8;  // the length bytes are not part of the message
        Update(tail, 8);
        for (int i = 0; i < 5; ++i) {
            out[i * 4] = static_cast<uint8_t>(h[i] >> 24);
            out[i * 4 + 1] = static_cast<uint8_t>(h[i] >> 16);
            out[i * 4 + 2] = static_cast<uint8_t>(h[i] >> 8);
            out[i * 4 + 3] = static_cast<uint8_t>(h[i]);
        }
    }
};

struct Sha256 {
    uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    uint64_t length = 0;
    uint8_t buffer[64] = {};
    size_t buffered = 0;

    static uint32_t Ror(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }

    void Block(const uint8_t* p) {
        static const uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
            0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
            0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
            0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
            0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
            0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
            0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
            0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
            0xc67178f2u};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) |
                   (uint32_t(p[i * 4 + 2]) << 8) | uint32_t(p[i * 4 + 3]);
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = Ror(w[i - 15], 7) ^ Ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = Ror(w[i - 2], 17) ^ Ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = Ror(e, 6) ^ Ror(e, 11) ^ Ror(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            const uint32_t S0 = Ror(a, 2) ^ Ror(a, 13) ^ Ror(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void Update(const uint8_t* data, size_t size) {
        length += size;
        while (size) {
            const size_t take = std::min(size, 64 - buffered);
            std::memcpy(buffer + buffered, data, take);
            buffered += take;
            data += take;
            size -= take;
            if (buffered == 64) { Block(buffer); buffered = 0; }
        }
    }

    void Final(uint8_t out[32]) {
        const uint64_t bits = length * 8;
        const uint8_t pad = 0x80;
        Update(&pad, 1);
        const uint8_t zero = 0;
        while (buffered != 56) Update(&zero, 1);
        uint8_t tail[8];
        for (int i = 0; i < 8; ++i) tail[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
        length -= 8;
        Update(tail, 8);
        for (int i = 0; i < 8; ++i) {
            out[i * 4] = static_cast<uint8_t>(h[i] >> 24);
            out[i * 4 + 1] = static_cast<uint8_t>(h[i] >> 16);
            out[i * 4 + 2] = static_cast<uint8_t>(h[i] >> 8);
            out[i * 4 + 3] = static_cast<uint8_t>(h[i]);
        }
    }
};

}  // namespace sha

// ---------- Helpers (from Python span/unpack) ----------

static bool ReadBytes(const uint8_t* data, size_t size, size_t offset, void* out, size_t len) {
    if (offset + len > size) return false;
    std::memcpy(out, data + offset, len);
    return true;
}

template<typename T>
static bool Unpack(const uint8_t* data, size_t size, size_t offset, T& out) {
    return ReadBytes(data, size, offset, &out, sizeof(T));
}

static bool ReadString(const uint8_t* data, size_t size, size_t offset, std::string& out) {
    if (offset >= size) return false;
    const char* start = reinterpret_cast<const char*>(data + offset);
    const char* end = reinterpret_cast<const char*>(std::memchr(start, 0, size - offset));
    if (!end) return false;
    out.assign(start, end - start);
    return true;
}

// ---------- NID hashing (from prepare.py nid()) ----------

static std::string ComputeNID(const std::string& name) {
    // salt = bytes.fromhex('518d64a635ded8c1e6b039b1c3e55230')
    static const uint8_t salt[16] = {
        0x51, 0x8d, 0x64, 0xa6, 0x35, 0xde, 0xd8, 0xc1,
        0xe6, 0xb0, 0x39, 0xb1, 0xc3, 0xe5, 0x52, 0x30
    };
    sha::Sha1 ctx;
    ctx.Update(reinterpret_cast<const uint8_t*>(name.data()), name.size());
    ctx.Update(salt, 16);
    uint8_t digest[20];
    ctx.Final(digest);
    // Take first 8 bytes, reverse, base64, strip =, replace / with -
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) {
        v = (v << 8) | digest[i];
    }
    // Base64 encode 8 bytes (64 bits = 11 base64 chars)
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (int i = 5; i >= 0; --i) {
        out.push_back(b64[(v >> (i * 6)) & 0x3F]);
    }
    // Remove trailing = and replace / with -
    while (!out.empty() && out.back() == '=') out.pop_back();
    for (char& c : out) if (c == '/') c = '-';
    return out;
}

// ---------- encode_id (from link_libc.py) ----------

static std::string EncodeID(uint64_t value) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-";
    if (value == 0) return "A";
    std::string result;
    while (value) {
        result.push_back(alphabet[value & 63]);
        value >>= 6;
    }
    std::reverse(result.begin(), result.end());
    return result;
}

// ---------- SELF/ELF Parsing (from prepare.py parse_self/parse_elf) ----------

struct ProgramHeader {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
};

struct DynamicTag {
    uint64_t tag;
    uint64_t value;
};

struct Symbol {
    std::string name;
    uint8_t type;      // info & 15
    uint8_t binding;   // info >> 4
    uint16_t section;
    uint64_t value;
    uint64_t size;
    // identity = (nid, (lib_name, lib_ver), (mod_name, mod_ver))
    std::string identity_nid;
    std::pair<std::string, uint16_t> identity_lib;
    std::pair<std::string, uint16_t> identity_mod;
    bool has_identity = false;
};

struct Relocation {
    uint64_t target;
    uint32_t kind;
    uint32_t symid;
    int64_t addend;
};

struct SelfFile {
    std::vector<uint8_t> elf;  // reconstructed ELF image (up to last loadable segment)
    std::vector<ProgramHeader> ph;
    uint64_t phoff = 0;        // e_phoff (where the program header table sits in the ELF)
    std::map<uint64_t, uint64_t> dynamic_tags;  // tag -> value
    std::vector<DynamicTag> dynamic_list;   // all (tag, value) pairs in file order (tags can repeat)
    std::vector<Symbol> symbols;
    std::vector<Relocation> relocations;
    std::map<std::string, std::pair<std::string, uint16_t>> libraries;  // encode_id -> (name, ver)
    std::map<std::string, std::pair<std::string, uint16_t>> modules;    // encode_id -> (name, ver)
    std::string sha256;
    std::vector<int> missing_ph_indices;
    uint64_t entry_point = 0;
    bool parse_ok = false;
    std::string error;
};

static bool ParseELF(const uint8_t* data, size_t size, SelfFile& out, bool strict_size_check = true) {
    // Standard ELF64 header
    if (size < 64) { out.error = "ELF too small"; return false; }
    if (data[0] != 0x7f || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') { out.error = "not an ELF"; return false; }
    if (data[4] != 2 || data[5] != 1 || data[6] != 1) { out.error = "not 64-bit LE ELF"; return false; }
    uint16_t phentsize = *reinterpret_cast<const uint16_t*>(data + 54);
    uint16_t phnum = *reinterpret_cast<const uint16_t*>(data + 56);
    uint64_t phoff = *reinterpret_cast<const uint64_t*>(data + 32);
    if (phentsize != 56 || phnum == 0 || phnum > 256) { out.error = "bad phentsize/phnum"; return false; }
    if (phoff + phnum * 56 > size) { out.error = "phdr table exceeds ELF size"; return false; }

    out.phoff = phoff;
    out.ph.resize(phnum);
    for (uint16_t i = 0; i < phnum; ++i) {
        size_t off = phoff + i * 56;
        out.ph[i].type = *reinterpret_cast<const uint32_t*>(data + off);
        out.ph[i].flags = *reinterpret_cast<const uint32_t*>(data + off + 4);
        out.ph[i].offset = *reinterpret_cast<const uint64_t*>(data + off + 8);
        out.ph[i].vaddr = *reinterpret_cast<const uint64_t*>(data + off + 16);
        out.ph[i].paddr = *reinterpret_cast<const uint64_t*>(data + off + 24);
        out.ph[i].filesz = *reinterpret_cast<const uint64_t*>(data + off + 32);
        out.ph[i].memsz = *reinterpret_cast<const uint64_t*>(data + off + 40);
        out.ph[i].align = *reinterpret_cast<const uint64_t*>(data + off + 48);
    }

    // Entry point
    out.entry_point = *reinterpret_cast<const uint64_t*>(data + 24);

    // Build elf image up to last loadable segment (for plain ELF path; matches prepare.py parse_elf)
    size_t max_end = 0;
    for (const auto& p : out.ph) {
        if (p.filesz > 0) {
            max_end = std::max(max_end, static_cast<size_t>(p.offset + p.filesz));
        }
    }
    // Also include program headers themselves
    max_end = std::max(max_end, static_cast<size_t>(phoff + phnum * 56));
    if (strict_size_check && max_end > size) {
        out.error = "ELF segments exceed file size";
        return false;
    }
    if (strict_size_check) {
        // Plain ELF: the file IS the ELF, build the image
        out.elf.assign(data, data + max_end);
    }
    // SELF path: caller will rebuild the ELF image from SELF segments
    return true;
}

static bool ParseSelf(const uint8_t* data, size_t size, SelfFile& out) {
    if (size < 4) { out.error = "file too small for magic"; return false; }
    // Check for SELF magic: 'O\x15=\x1d' (0x4f, 0x15, 0x3d, 0x1d)
    if (data[0] == 0x4f && data[1] == 0x15 && data[2] == 0x3d && data[3] == 0x1d) {
        if (size < 32) { out.error = "file too small for SELF header"; return false; }
        uint16_t count = *reinterpret_cast<const uint16_t*>(data + 24);
        size_t base = 32 + count * 32;
        if (base + 64 > size) { out.error = "SELF base exceeds file size (count=" + std::to_string(count) + ", base=" + std::to_string(base) + ")"; return false; }
        // ELF header at base
        if (!ParseELF(data + base, size - base, out, false)) { if (out.error.empty()) out.error = "ParseELF failed at base=" + std::to_string(base); return false; }
        // Rebuild the ELF image exactly like prepare.py's parse_self:
        // end = max over ALL ph of (offset + filesz)
        size_t end = 0;
        for (const auto& p : out.ph) {
            if (p.filesz > 0) {
                end = std::max(end, static_cast<size_t>(p.offset + p.filesz));
            }
        }
        if (end > 512ull * 1024 * 1024) {
            out.error = "probe image exceeds 512 MiB limit";
            return false;
        }
        out.elf.assign(end, 0);
        // Copy the ELF header + program header table from the SELF file
        size_t header_end = out.phoff + out.ph.size() * 56;
        if (header_end > out.elf.size()) out.elf.resize(header_end, 0);
        std::memcpy(out.elf.data(), data + base, header_end);

        // The byte ranges of the reconstructed ELF that hold real data (prepare.py's `covered`)
        std::vector<std::pair<size_t, size_t>> covered;
        covered.reserve(count + 1);
        covered.emplace_back(0, header_end);

        // Segments from SELF metadata
        struct SelfSeg { uint64_t flags, off, size, mem; };
        std::vector<SelfSeg> segs;
        segs.reserve(count);
        for (uint16_t i = 0; i < count; ++i) {
            size_t off = 32 + i * 32;
            if (off + 32 > size) { out.error = "SELF segment table entry " + std::to_string(i) + " exceeds file"; return false; }
            SelfSeg s;
            s.flags = *reinterpret_cast<const uint64_t*>(data + off);
            s.off = *reinterpret_cast<const uint64_t*>(data + off + 8);
            s.size = *reinterpret_cast<const uint64_t*>(data + off + 16);
            s.mem = *reinterpret_cast<const uint64_t*>(data + off + 24);
            segs.push_back(s);
        }

        // Each SELF segment points at an ELF program header: index = (flags >> 20) & 4095.
        for (size_t si = 0; si < segs.size(); ++si) {
            const auto& seg = segs[si];
            if (!(seg.flags & 0x800)) continue;  // no data in the file for this segment
            if (seg.flags & 10) {
                out.error = "file is still encrypted/compressed (seg " + std::to_string(si) + ")";
                return false;
            }
            uint16_t index = static_cast<uint16_t>((seg.flags >> 20) & 4095);
            if (index >= out.ph.size()) {
                out.error = "invalid segment index " + std::to_string(index) + " in SELF seg " + std::to_string(si);
                return false;
            }
            auto& p = out.ph[index];
            if (seg.size != p.filesz || seg.size != seg.mem) {
                out.error = "unsupported blocked segment layout (seg " + std::to_string(si) + " index " + std::to_string(index) + ": seg.size=" + std::to_string(seg.size) + " p.filesz=" + std::to_string(p.filesz) + " seg.mem=" + std::to_string(seg.mem) + ")";
                return false;
            }
            if (seg.off + seg.size > size) {
                out.error = "segment exceeds file (seg " + std::to_string(si) + ")";
                return false;
            }
            if (p.offset + p.filesz > out.elf.size()) {
                out.elf.resize(p.offset + p.filesz, 0);
            }
            std::memcpy(out.elf.data() + p.offset, data + seg.off, seg.size);
            covered.emplace_back(p.offset, p.offset + p.filesz);
        }

        // The required segments must all be covered by the data we copied.
        for (size_t i = 0; i < out.ph.size(); ++i) {
            if (out.ph[i].filesz == 0) continue;
            bool is_covered = false;
            for (const auto& [a, z] : covered) {
                if (a <= out.ph[i].offset && out.ph[i].offset + out.ph[i].filesz <= z) {
                    is_covered = true;
                    break;
                }
            }
            if (!is_covered) {
                out.missing_ph_indices.push_back(static_cast<int>(i));
                if (out.ph[i].type == 1 || out.ph[i].type == 2 || out.ph[i].type == 0x61000000 ||
                    out.ph[i].type == 0x61000010) {
                    out.error = "required segment " + std::to_string(i) + " is unavailable";
                    return false;
                }
            }
        }
        out.parse_ok = true;
        return true;
    }
    // Plain ELF
    if (data[0] == 0x7f && data[1] == 'E' && data[2] == 'L' && data[3] == 'F') {
        return ParseELF(data, size, out);
    }
    out.error = "not a PS4 SELF or ELF";
    return false;
}

static bool ParseDynamic(const SelfFile& f, std::map<uint64_t, uint64_t>& tags, std::vector<DynamicTag>& list) {
    auto it = std::find_if(f.ph.begin(), f.ph.end(), [](const ProgramHeader& p) { return p.type == 2; });
    if (it == f.ph.end()) return false;
    const ProgramHeader& dp = *it;
    if (dp.offset + dp.filesz > f.elf.size()) return false;
    for (uint64_t pos = dp.offset; pos + 16 <= dp.offset + dp.filesz; pos += 16) {
        uint64_t tag = *reinterpret_cast<const uint64_t*>(f.elf.data() + pos);
        uint64_t value = *reinterpret_cast<const uint64_t*>(f.elf.data() + pos + 8);
        if (tag == 0) break;
        tags[tag] = value;
        list.push_back({tag, value});
    }
    return true;
}

static std::string GetString(const std::vector<uint8_t>& blob, size_t offset) {
    if (offset >= blob.size()) return "";
    const char* start = reinterpret_cast<const char*>(blob.data() + offset);
    const char* end = reinterpret_cast<const char*>(std::memchr(start, 0, blob.size() - offset));
    if (!end) return "";
    return std::string(start, end - start);
}

static bool ParseModule(const std::vector<uint8_t>& file_data, SelfFile& out) {
    if (!ParseSelf(file_data.data(), file_data.size(), out)) {
        if (out.error.empty()) out.error = "ParseSelf failed";
        return false;
    }
    if (!ParseDynamic(out, out.dynamic_tags, out.dynamic_list)) {
        out.error = "ParseDynamic failed (no PT_DYNAMIC segment)";
        return false;
    }

    // Find SCE blob (type 0x61000000)
    auto it = std::find_if(out.ph.begin(), out.ph.end(), [](const ProgramHeader& p) { return p.type == 0x61000000; });
    if (it == out.ph.end()) {
        out.error = "SCE blob segment (type 0x61000000) not found";
        return false;
    }
    const ProgramHeader& lp = *it;
    if (lp.offset + lp.filesz > out.elf.size()) {
        out.error = "SCE blob exceeds reconstructed ELF size";
        return false;
    }
    std::vector<uint8_t> blob(out.elf.begin() + lp.offset, out.elf.begin() + lp.offset + lp.filesz);

    auto str_off_it = out.dynamic_tags.find(0x61000035);
    auto str_sz_it = out.dynamic_tags.find(0x61000037);
    if (str_off_it == out.dynamic_tags.end() || str_sz_it == out.dynamic_tags.end()) {
        out.error = "string table tags (0x61000035/0x61000037) not found";
        return false;
    }
    size_t str_off = static_cast<size_t>(str_off_it->second);
    size_t str_sz = static_cast<size_t>(str_sz_it->second);

    // DEBUG: log string table info
    LOGE("DEBUG ParseModule: blob size=%zu, lp.offset=%llu, lp.vaddr=%llu, str_off=%zu, str_sz=%zu",
         blob.size(), (unsigned long long)lp.offset, (unsigned long long)lp.vaddr, str_off, str_sz);

    // Check if str_off is virtual address (need to subtract blob vaddr)
    if (str_off >= lp.vaddr && str_off < lp.vaddr + lp.filesz) {
        str_off = str_off - lp.vaddr;
        LOGE("DEBUG: adjusted str_off to blob-relative = %zu", str_off);
    }

    if (str_off + str_sz > blob.size()) {
        out.error = "string table exceeds blob size";
        return false;
    }
    std::vector<uint8_t> strings(blob.begin() + str_off, blob.begin() + str_off + str_sz);

    // DEBUG: dump first few strings from string table
    LOGE("DEBUG: string table first 200 bytes:");
    for (size_t i = 0; i < std::min<size_t>(200, strings.size()); ) {
        if (strings[i] == 0) {
            LOGE("  [%zu] = (empty)", i);
            i++;
        } else {
            size_t start = i;
            while (i < strings.size() && strings[i] != 0) i++;
            std::string s(reinterpret_cast<const char*>(&strings[start]), i - start);
            LOGE("  [%zu] = '%s'", start, s.c_str());
        }
    }

    // Libraries and modules tables (iterate list, not map — tags can repeat!)
    for (const auto& dt : out.dynamic_list) {
        if (dt.tag == 0x61000013 || dt.tag == 0x61000015 || dt.tag == 0x6100000d || dt.tag == 0x6100000f) {
            std::string key = EncodeID(dt.value >> 48);
            // dt.value & 0xffffffff is offset within string table (like symbol n)
            std::string name = GetString(strings, static_cast<size_t>(dt.value & 0xffffffff));
            uint16_t ver = static_cast<uint16_t>((dt.value >> 32) & 65535);
            auto& table = (dt.tag == 0x61000013 || dt.tag == 0x61000015) ? out.libraries : out.modules;
            if (table.count(key) && table[key] != std::make_pair(name, ver)) {
                out.error = "conflicting module/library IDs for " + key;
                return false;
            }
            table[key] = {name, ver};
        }
    }

    auto sym_off_it = out.dynamic_tags.find(0x61000039);
    auto sym_sz_it = out.dynamic_tags.find(0x6100003f);
    if (sym_off_it == out.dynamic_tags.end() || sym_sz_it == out.dynamic_tags.end()) {
        out.error = "symbol table tags (0x61000039/0x6100003f) not found";
        return false;
    }
    size_t sym_off = static_cast<size_t>(sym_off_it->second);
    size_t sym_sz = static_cast<size_t>(sym_sz_it->second);
    if (sym_off + sym_sz > blob.size()) {
        out.error = "symbol table exceeds blob size";
        return false;
    }
    if (sym_sz % 24 != 0) {
        out.error = "symbol table size not multiple of 24";
        return false;
    }

    out.symbols.reserve(sym_sz / 24);
    for (size_t pos = 0; pos < sym_sz; pos += 24) {
        uint32_t n = *reinterpret_cast<const uint32_t*>(blob.data() + sym_off + pos);
        uint8_t info = blob[sym_off + pos + 4];
        uint8_t other = blob[sym_off + pos + 5];
        uint16_t section = *reinterpret_cast<const uint16_t*>(blob.data() + sym_off + pos + 6);
        uint64_t value = *reinterpret_cast<const uint64_t*>(blob.data() + sym_off + pos + 8);
        uint64_t size = *reinterpret_cast<const uint64_t*>(blob.data() + sym_off + pos + 16);
        std::string name = GetString(strings, n);
        Symbol sym;
        sym.name = name;
        sym.type = info & 15;
        sym.binding = info >> 4;
        sym.section = section;
        sym.value = value;
        sym.size = size;
        if (!name.empty()) {
            size_t p1 = name.find('#');
            size_t p2 = name.find('#', p1 + 1);
            if (p1 != std::string::npos && p2 != std::string::npos) {
                sym.identity_nid = name.substr(0, p1);
                std::string lib_key = name.substr(p1 + 1, p2 - p1 - 1);
                std::string mod_key = name.substr(p2 + 1);
                auto lit = out.libraries.find(lib_key);
                auto mit = out.modules.find(mod_key);
                if (lit != out.libraries.end() && mit != out.modules.end()) {
                    sym.identity_lib = lit->second;
                    sym.identity_mod = mit->second;
                    sym.has_identity = true;
                }
            }
        }
        out.symbols.push_back(std::move(sym));
    }

    // Relocations: (0x61000029, 0x6100002d) and (0x6100002f, 0x61000031)
    for (const auto& [ot, st] : std::array<std::pair<uint64_t, uint64_t>, 2>{std::make_pair(0x61000029, 0x6100002d), std::make_pair(0x6100002f, 0x61000031)}) {
        auto oit = out.dynamic_tags.find(ot);
        auto sit = out.dynamic_tags.find(st);
        if (oit == out.dynamic_tags.end() || sit == out.dynamic_tags.end()) continue;
        size_t rel_off = static_cast<size_t>(oit->second);
        size_t rel_sz = static_cast<size_t>(sit->second);
        if (rel_off + rel_sz > blob.size()) return false;
        if (rel_sz % 24 != 0) return false;
        for (size_t pos = 0; pos < rel_sz; pos += 24) {
            uint64_t target = *reinterpret_cast<const uint64_t*>(blob.data() + rel_off + pos);
            uint64_t info = *reinterpret_cast<const uint64_t*>(blob.data() + rel_off + pos + 8);
            int64_t addend = *reinterpret_cast<const int64_t*>(blob.data() + rel_off + pos + 16);
            Relocation rel;
            rel.target = target;
            rel.kind = static_cast<uint32_t>(info & 0xffffffff);
            rel.symid = static_cast<uint32_t>(info >> 32);
            rel.addend = addend;
            out.relocations.push_back(rel);
        }
    }

    // SHA256 (self-contained)
    sha::Sha256 ctx;
    ctx.Update(file_data.data(), file_data.size());
    uint8_t hash[32];
    ctx.Final(hash);
    char hex[65];
    for (int i = 0; i < 32; ++i) sprintf(hex + i * 2, "%02x", hash[i]);
    out.sha256 = std::string(hex, 64);

    return true;
}

// ---------- SFO parsing (from prepare.py sfo()) ----------

struct SfoData {
    std::string title_id;
    std::map<std::string, uint32_t> user_params;
};

static bool ParseSfo(const std::vector<uint8_t>& data, SfoData& out) {
    if (data.size() < 20) return false;
    if (data[0] != 0 || data[1] != 'P' || data[2] != 'S' || data[3] != 'F') return false;
    uint32_t keys_off = *reinterpret_cast<const uint32_t*>(data.data() + 8);
    uint32_t values_off = *reinterpret_cast<const uint32_t*>(data.data() + 12);
    uint32_t count = *reinterpret_cast<const uint32_t*>(data.data() + 16);
    if (20 + count * 16 > data.size()) return false;
    for (uint32_t i = 0; i < count; ++i) {
        size_t off = 20 + i * 16;
        uint16_t key_off = *reinterpret_cast<const uint16_t*>(data.data() + off);
        uint16_t fmt = *reinterpret_cast<const uint16_t*>(data.data() + off + 2);
        uint32_t size = *reinterpret_cast<const uint32_t*>(data.data() + off + 4);
        uint32_t capacity = *reinterpret_cast<const uint32_t*>(data.data() + off + 8);
        uint32_t val_off = *reinterpret_cast<const uint32_t*>(data.data() + off + 12);
        if (keys_off + key_off >= data.size()) return false;
        const char* key_start = reinterpret_cast<const char*>(data.data() + keys_off + key_off);
        const char* key_end = reinterpret_cast<const char*>(std::memchr(key_start, 0, data.size() - keys_off - key_off));
        if (!key_end) return false;
        std::string key(key_start, key_end - key_start);
        if (values_off + val_off + size > data.size()) return false;
        if (fmt == 0x404) {  // int
            if (size == 4) {
                uint32_t val = *reinterpret_cast<const uint32_t*>(data.data() + values_off + val_off);
                out.user_params[key] = val;
            }
        }
    }
    auto it = out.user_params.find("TITLE_ID");
    if (it != out.user_params.end()) out.title_id = it->second;
    return true;
}

// ---------- FS_LOAD patching (from prepare.py patch_fs_loads) ----------

static const uint8_t FS_LOAD[9] = {0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00};

static size_t PatchFsLoads(std::vector<uint8_t>& image, const std::vector<ProgramHeader>& ph, uint64_t base) {
    size_t patched = 0;
    for (const auto& p : ph) {
        if (p.type != 1 || !(p.flags & 1)) continue;
        uint64_t start = base + p.vaddr;
        uint64_t end = base + p.vaddr + p.filesz;
        if (end > image.size()) continue;
        for (size_t at = static_cast<size_t>(start); at + 9 <= static_cast<size_t>(end); ++at) {
            if (std::memcmp(image.data() + at, FS_LOAD, 9) == 0) {
                image[at] = 0x65;  // GS prefix
                ++patched;
                at += 8;
            }
        }
    }
    return patched;
}

// ---------- Mapped check ----------

static bool IsMapped(uint64_t addr, uint64_t size, const std::vector<ProgramHeader>& loads) {
    for (const auto& p : loads) {
        if (p.vaddr <= addr && addr + size <= p.vaddr + p.memsz) return true;
    }
    return false;
}

// ---------- Main LinkModules implementation ----------

struct ModuleData {
    std::string filename;
    SelfFile file;
    uint64_t base_addr = 0;
    uint64_t size = 0;
    uint64_t entry_point = 0;
    bool is_eboot = false;
    std::map<std::string, std::pair<uint64_t, uint8_t>> exports;  // identity -> (addr, kind)
};

LinkModulesResult LinkModules(const LinkModulesOptions& opts) {
    return LinkModulesWithProgress(opts, [](float, const std::string&) {});
}

LinkModulesResult LinkModulesWithProgress(const LinkModulesOptions& opts, ProgressCallback progress) {
    LinkModulesResult result;
    try {
        auto report_progress = [&](float p, const std::string& msg) {
            if (opts.verbose) progress(p, msg);
        };

        fs::path game_dir = opts.game_dir;
        fs::path output_dir = opts.output_dir;
        if (!fs::exists(game_dir / "eboot.bin")) {
            result.error = "eboot.bin not found in game_dir";
            return result;
        }
        if (!fs::exists(game_dir / "sce_module")) {
            result.error = "sce_module directory not found";
            return result;
        }
        fs::create_directories(output_dir);

        report_progress(0.05f, "Parsing eboot.bin...");

        // ---- 1. Parse eboot.bin (prepare phase) ----
        std::vector<uint8_t> eboot_data;
        {
            std::ifstream f(game_dir / "eboot.bin", std::ios::binary);
            f.seekg(0, std::ios::end);
            eboot_data.resize(f.tellg());
            f.seekg(0);
            f.read(reinterpret_cast<char*>(eboot_data.data()), eboot_data.size());
        }

        SelfFile eboot;
        if (!ParseModule(eboot_data, eboot)) {
            result.error = "Failed to parse eboot.bin: " + eboot.error;
            return result;
        }

        // Loadable segments from eboot
        std::vector<ProgramHeader> eboot_loads;
        for (const auto& p : eboot.ph) {
            if (p.type == 1 || p.type == 0x61000010) eboot_loads.push_back(p);
        }
        if (eboot_loads.empty()) {
            result.error = "eboot has no loadable segments";
            return result;
        }

        // Build initial image from eboot
        uint64_t image_size = 0;
        for (const auto& p : eboot_loads) {
            image_size = std::max(image_size, p.vaddr + p.memsz);
        }
        if (image_size > 512 * 1024 * 1024) {
            result.error = "image exceeds 512 MiB limit";
            return result;
        }
        std::vector<uint8_t> image(image_size);
        for (const auto& p : eboot_loads) {
            if (p.filesz > p.memsz) {
                result.error = "eboot segment filesz > memsz";
                return result;
            }
            std::memcpy(image.data() + p.vaddr, eboot.elf.data() + p.offset, p.filesz);
        }

        report_progress(0.15f, "Processing eboot relocations...");

        // Process eboot relocations -> build import names and relocs for BBPROBE2
        std::vector<std::string> import_names;
        std::unordered_map<uint32_t, uint32_t> import_index_map;  // symid -> index
        struct BbReloc { uint64_t target; uint32_t kind; uint64_t value; int64_t addend; };
        std::vector<BbReloc> bb_relocs;
        for (const auto& rel : eboot.relocations) {
            if (!IsMapped(rel.target, 8, eboot_loads)) {
                result.error = "relocation outside mapped segments";
                return result;
            }
            if (rel.kind == 8) {  // RELATIVE
                bb_relocs.push_back({rel.target, 0, static_cast<uint32_t>(rel.addend), 0});
            } else if (rel.kind == 16) {  // TLS
                // Unsupported for eboot main
                continue;
            } else if (rel.kind == 1 || rel.kind == 6 || rel.kind == 7) {  // 64, GLOB_DAT, JUMP_SLOT
                if (rel.symid >= eboot.symbols.size()) {
                    result.error = "invalid symbol index in relocation";
                    return result;
                }
                const auto& sym = eboot.symbols[rel.symid];
                if (sym.section) {
                    if (sym.section == 0xfff1) {
                        // Local symbol value
                        uint64_t val = sym.value + static_cast<uint64_t>(rel.addend);
                        std::memcpy(image.data() + rel.target, &val, 8);
                    } else {
                        bb_relocs.push_back({rel.target, 0, sym.value + static_cast<uint64_t>(rel.addend), 0});
                    }
                } else if (!sym.has_identity && sym.binding == 2) {
                    // Weak undefined (module_start/stop) -> zero
                    uint64_t val = 0;
                    std::memcpy(image.data() + rel.target, &val, 8);
                } else {
                    // Import
                    uint32_t idx;
                    auto it = import_index_map.find(rel.symid);
                    if (it == import_index_map.end()) {
                        idx = static_cast<uint32_t>(import_names.size());
                        import_index_map[rel.symid] = idx;
                        import_names.push_back(sym.name);
                    } else {
                        idx = it->second;
                    }
                    uint32_t rk = (sym.type == 1) ? 2 : 1;  // function=2, data=1
                    if ((rk == 1 && rel.addend != 0) || rel.addend < 0 || rel.addend >= 4096) {
                        result.error = "unsupported import addend";
                        return result;
                    }
                    bb_relocs.push_back({rel.target, rk, idx, static_cast<int64_t>(rel.addend)});
                }
            }
        }

        report_progress(0.25f, "Patching FS_LOAD...");

        // Patch FS_LOAD in eboot
        size_t fs_patched = PatchFsLoads(image, eboot_loads, 0);

        // Find procparam and main TLS
        uint64_t procparam_vaddr = 0;
        uint64_t main_tls_vaddr = 0, main_tls_filesz = 0, main_tls_memsz = 0, main_tls_align = 0;
        for (const auto& p : eboot.ph) {
            if (p.type == 0x61000001) procparam_vaddr = p.vaddr;
            if (p.type == 7) {
                main_tls_vaddr = p.vaddr;
                main_tls_filesz = p.filesz;
                main_tls_memsz = p.memsz;
                main_tls_align = p.align;
            }
        }

        report_progress(0.35f, "Parsing PRX modules...");

        // ---- 2. Parse bundled PRX modules (link_modules phase) ----
        // Default modules: libc.prx, libSceFios2.prx + sys_modules (user firmware)
        std::vector<std::string> module_names = {"libc.prx", "libSceFios2.prx"};
        for (const auto& sys_mod : opts.sys_modules) {
            if (!sys_mod.empty() && fs::exists(sys_mod)) {
                module_names.push_back(sys_mod);
            } else if (!sys_mod.empty()) {
                LOGE("WARNING: sys_module not found: %s", sys_mod.c_str());
            }
        }

        struct ModInfo {
            std::string filename;
            SelfFile file;
            std::vector<ProgramHeader> loads;
            uint64_t base_addr = 0;
            uint64_t size = 0;
            uint64_t entry_point = 0;
            uint64_t tls_vaddr = 0;
            uint64_t tls_memsz = 0;
            uint64_t tls_filesz = 0;
            int tls_module = 0;
            size_t tls_relocs = 0;
            size_t export_count = 0;
        };

        // Parse each PRX module
        std::vector<ModInfo> mods;
        mods.reserve(module_names.size());
        for (const auto& name : module_names) {
            report_progress(0.35f + 0.1f * mods.size() / module_names.size(), "Reading " + name + "...");
            // Bundled modules live in <game>/sce_module/, sys modules are absolute user paths
            fs::path mod_path = fs::path(name).is_absolute() ? fs::path(name) : (game_dir / "sce_module" / name);
            std::string display_name = mod_path.filename().string();
            if (!fs::exists(mod_path)) {
                result.error = "Module not found: " + display_name;
                return result;
            }
            std::vector<uint8_t> mod_data;
            {
                std::ifstream f(mod_path, std::ios::binary);
                f.seekg(0, std::ios::end);
                size_t sz = static_cast<size_t>(f.tellg());
                f.seekg(0);
                LOGE("PRX %s: file size = %zu bytes", display_name.c_str(), sz);
                mod_data.resize(sz);
                f.read(reinterpret_cast<char*>(mod_data.data()), sz);
            }
            LOGE("PRX %s: read complete, calling ParseModule", display_name.c_str());
            SelfFile mod_file;
            if (!ParseModule(mod_data, mod_file)) {
                result.error = "Failed to parse " + display_name + ": " + mod_file.error;
                LOGE("PRX %s: ParseModule failed: %s", display_name.c_str(), mod_file.error.c_str());
                return result;
            }
            LOGE("PRX %s: ParseModule OK, elf size = %zu, ph count = %zu", name.c_str(), mod_file.elf.size(), mod_file.ph.size());
            ModInfo mi;
            mi.filename = name;
            mi.file = std::move(mod_file);
            for (const auto& p : mi.file.ph) {
                if (p.type == 1 || p.type == 0x61000010) mi.loads.push_back(p);
            }
            mods.push_back(std::move(mi));
        }

        // ---- 3. Link modules (assign addresses, resolve imports, apply relocations) ----
        // Build eboot's library/module reverse maps (identity tuple -> key)
        // eboot.libraries: key (encode_id) -> (name, ver)
        // We need: (name, ver) -> key
        std::map<std::pair<std::string, uint16_t>, std::string> main_libraries;
        std::map<std::pair<std::string, uint16_t>, std::string> main_modules;
        for (const auto& [key, val] : eboot.libraries) {
            main_libraries[val] = key;
        }
        for (const auto& [key, val] : eboot.modules) {
            main_modules[val] = key;
        }

        // Identity tuple: (nid, libname, libver, modname, modver)
        struct Identity {
            std::string nid;
            std::string libname;
            uint16_t libver;
            std::string modname;
            uint16_t modver;
            bool operator<(const Identity& other) const {
                if (nid != other.nid) return nid < other.nid;
                if (libname != other.libname) return libname < other.libname;
                if (libver != other.libver) return libver < other.libver;
                if (modname != other.modname) return modname < other.modname;
                return modver < other.modver;
            }
            bool operator==(const Identity& other) const {
                return nid == other.nid && libname == other.libname && libver == other.libver
                    && modname == other.modname && modver == other.modver;
            }
        };

        auto MakeIdentity = [](const Symbol& sym) -> Identity {
            Identity id;
            id.nid = sym.identity_nid;
            id.libname = sym.identity_lib.first;
            id.libver = sym.identity_lib.second;
            id.modname = sym.identity_mod.first;
            id.modver = sym.identity_mod.second;
            return id;
        };

        // eboot imports: map identity tuple -> import index (preserves insertion order via vector)
        // Use optional<Identity> to handle imports with <3 parts (identity = nullopt)
        std::map<Identity, uint32_t> identities_map;
        std::vector<std::pair<std::optional<Identity>, uint32_t>> identities_order;  // preserves insertion order
        LOGE("DEBUG: eboot.libraries size = %zu, eboot.modules size = %zu", eboot.libraries.size(), eboot.modules.size());
        for (uint32_t i = 0; i < import_names.size(); ++i) {
            const std::string& raw = import_names[i];
            size_t p1 = raw.find('#');
            size_t p2 = raw.find('#', p1 + 1);
            if (p1 != std::string::npos && p2 != std::string::npos) {
                std::string nid = raw.substr(0, p1);
                std::string lib_key = raw.substr(p1 + 1, p2 - p1 - 1);
                std::string mod_key = raw.substr(p2 + 1);
                auto lit = eboot.libraries.find(lib_key);
                auto mit = eboot.modules.find(mod_key);
                if (lit != eboot.libraries.end() && mit != eboot.modules.end()) {
                    Identity id;
                    id.nid = nid;
                    id.libname = lit->second.first;
                    id.libver = lit->second.second;
                    id.modname = mit->second.first;
                    id.modver = mit->second.second;
                    identities_map[id] = i;
                    identities_order.emplace_back(id, i);
                } else {
                    if (i < 5) LOGE("DEBUG: import %d: raw='%s' lib_key='%s' mod_key='%s' lib_found=%d mod_found=%d", i, raw.c_str(), lib_key.c_str(), mod_key.c_str(), lit != eboot.libraries.end(), mit != eboot.modules.end());
                    identities_order.emplace_back(std::nullopt, i);
                }
            } else {
                // Import name doesn't have 3 parts (e.g., "nid#libname") - identity is nullopt
                identities_order.emplace_back(std::nullopt, i);
            }
        }
        LOGE("DEBUG: identities map size = %zu, order size = %zu", identities_map.size(), identities_order.size());

        // Helper to get import index (reuses existing or creates new) - mirrors PC imported()
        auto GetImportIndex = [&](const Identity& id) -> uint32_t {
            auto it = identities_map.find(id);
            if (it != identities_map.end()) return it->second;
            // New import: derive name from eboot's tables (main_libraries, main_modules map (name,ver) -> key)
            std::string name;
            auto lit = main_libraries.find({id.libname, id.libver});
            auto mit = main_modules.find({id.modname, id.modver});
            if (lit != main_libraries.end() && mit != main_modules.end()) {
                // Use eboot's keys (matching PC: main-program spelling)
                name = id.nid + "#" + lit->second + "#" + mit->second;
            } else {
                // Fallback: NID#libname (matching PC: lib[0] is the tuple's name, not first char)
                name = id.nid + "#" + id.libname;
            }
            uint32_t idx = static_cast<uint32_t>(import_names.size());
            identities_map[id] = idx;
            identities_order.emplace_back(id, idx);
            import_names.push_back(name);
            return idx;
        };

        // Build exports from PRX modules ONLY (not eboot) - match PC behavior
        std::map<Identity, std::pair<uint64_t, uint8_t>> global_exports;  // identity -> (addr, kind)
        std::map<std::pair<std::string, std::string>, std::vector<std::pair<uint64_t, uint8_t>>> by_nid_lib;  // (nid, libname) -> list of (addr, kind)

        report_progress(0.5f, "Linking modules...");

        uint64_t base = (image_size + 65535) & ~65535ULL;
        int tls_module_counter = 2;  // module IDs start at 2 (eboot doesn't count)

        for (size_t mi = 0; mi < mods.size(); ++mi) {
            auto& mod = mods[mi];
            if (mod.loads.empty()) continue;

            uint64_t mod_size = 0;
            for (const auto& p : mod.loads) {
                mod_size = std::max(mod_size, p.vaddr + p.memsz);
            }
            if (base + mod_size > 512 * 1024 * 1024) {
                result.error = "linked image exceeds 512 MiB";
                return result;
            }
            if (base + mod_size > image.size()) image.resize(base + mod_size);

            mod.base_addr = base;
            mod.size = mod_size;
            mod.entry_point = mod.file.dynamic_tags.count(12) ? (base + mod.file.dynamic_tags[12]) : 0;

            // Copy segment data
            for (const auto& p : mod.loads) {
                if (p.filesz > p.memsz) {
                    result.error = "invalid segment size in " + mod.filename;
                    return result;
                }
                if (p.offset + p.filesz > mod.file.elf.size()) {
                    result.error = "segment exceeds file in " + mod.filename;
                    return result;
                }
                std::memcpy(image.data() + base + p.vaddr, mod.file.elf.data() + p.offset, p.filesz);
            }

            // TLS info
            for (const auto& p : mod.file.ph) {
                if (p.type == 7) {
                    mod.tls_vaddr = base + p.vaddr;
                    mod.tls_filesz = p.filesz;
                    mod.tls_memsz = p.memsz;
                    mod.tls_module = tls_module_counter++;
                    break;
                }
            }

            // Process relocations
            for (const auto& rel : mod.file.relocations) {
                if (!IsMapped(rel.target, 8, mod.loads)) {
                    result.error = "relocation outside image in " + mod.filename;
                    return result;
                }
                uint64_t target = base + rel.target;
                if (rel.kind == 8) {  // RELATIVE
                    bb_relocs.push_back({target, 0, base + static_cast<uint64_t>(rel.addend), 0});
                } else if (rel.kind == 16) {  // TLS
                    if (rel.symid >= mod.file.symbols.size()) continue;
                    const auto& sym = mod.file.symbols[rel.symid];
                    if (sym.name.empty() && sym.type == 3 && rel.addend == 0 && mod.tls_module) {
                        uint64_t val = mod.tls_module;
                        std::memcpy(image.data() + target, &val, 8);
                        ++mod.tls_relocs;
                    }
                } else if (rel.kind == 1 || rel.kind == 6 || rel.kind == 7) {
                    if (rel.symid >= mod.file.symbols.size()) continue;
                    const auto& sym = mod.file.symbols[rel.symid];
                    if (sym.section) {
                        if (sym.section == 0xfff1) {
                            uint64_t val = sym.value + static_cast<uint64_t>(rel.addend);
                            std::memcpy(image.data() + target, &val, 8);
                        } else {
                            bb_relocs.push_back({target, 0, base + sym.value + static_cast<uint64_t>(rel.addend), 0});
                        }
                    } else if (!sym.has_identity && sym.binding == 2) {
                        // Weak undefined (module_start/stop) -> zero
                        uint64_t val = 0;
                        std::memcpy(image.data() + target, &val, 8);
                    } else {
                        Identity id = MakeIdentity(sym);
                        uint32_t idx = GetImportIndex(id);
                        uint32_t rk = (sym.type == 1) ? 2 : 1;
                        if ((rk == 1 && rel.addend != 0) || rel.addend < 0 || rel.addend >= 4096) {
                            result.error = "unsupported import addend in " + mod.filename;
                            return result;
                        }
                        bb_relocs.push_back({target, rk, idx, static_cast<int64_t>(rel.addend)});
                    }
                }
            }

            // Collect exports
            mod.export_count = 0;
            for (const auto& sym : mod.file.symbols) {
                if (sym.section && sym.binding >= 1 && sym.has_identity && (sym.type == 1 || sym.type == 2)) {
                    if (!IsMapped(sym.value, std::max<uint64_t>(1, sym.size), mod.loads)) continue;
                    Identity id = MakeIdentity(sym);
                    if (global_exports.count(id)) {
                        result.error = "ambiguous export in " + mod.filename + " for " + id.nid;
                        return result;
                    }
                    uint8_t kind = (sym.type == 1) ? 2 : 1;
                    global_exports[id] = {base + sym.value, kind};
                    // Also index by (nid, libname) for libSceLibcInternal fallback
                    by_nid_lib[{id.nid, id.libname}].push_back({base + sym.value, kind});
                    ++mod.export_count;
                }
            }

            // Patch FS_LOAD
            fs_patched += PatchFsLoads(image, mod.loads, base);

            base = (base + mod_size + 65535) & ~65535ULL;
        }

        report_progress(0.75f, "Resolving bindings...");
        LOGE("DEBUG: global_exports size = %zu, identities size = %zu, import_names size = %zu", global_exports.size(), identities_order.size(), import_names.size());
        {
            size_t dumped = 0;
            for (const auto& [eid, ev] : global_exports) {
                if (dumped++ >= 3) break;
                LOGE("DEBUG: export nid=%s lib=%s/%u mod=%s/%u addr=%llx", eid.nid.c_str(), eid.libname.c_str(), eid.libver, eid.modname.c_str(), eid.modver, (unsigned long long)ev.first);
            }
            dumped = 0;
            for (const auto& [iid, idx] : identities_order) {
                if (dumped++ >= 3) break;
                if (iid.has_value()) {
                    LOGE("DEBUG: import nid=%s lib=%s/%u mod=%s/%u idx=%u", iid->nid.c_str(), iid->libname.c_str(), iid->libver, iid->modname.c_str(), iid->modver, idx);
                } else {
                    LOGE("DEBUG: import <no-identity> name=%s idx=%u", import_names[idx].c_str(), idx);
                }
            }
        }

        // ---- 4. Build bindings (native exports for imports) ----
        struct Binding { uint64_t import_index; uint64_t address; uint64_t kind; };
        std::vector<Binding> bindings;
        std::vector<std::string> unresolved;

        for (const auto& [id_opt, idx] : identities_order) {
            if (!id_opt.has_value()) {
                // Import without full identity - cannot match against exports, mark unresolved
                unresolved.push_back(import_names[idx]);
                continue;
            }
            const Identity& id = *id_opt;
            auto it = global_exports.find(id);
            if (it != global_exports.end()) {
                bindings.push_back({idx, it->second.first, it->second.second});
            } else {
                // libSceLibcInternal fallback: if library is 'libSceLibcInternal', try to find same NID in 'libc'
                if (id.libname == "libSceLibcInternal") {
                    auto candidates = by_nid_lib.find({id.nid, "libc"});
                    if (candidates != by_nid_lib.end() && candidates->second.size() == 1) {
                        bindings.push_back({idx, candidates->second[0].first, candidates->second[0].second});
                        continue;
                    }
                }
                unresolved.push_back(import_names[idx]);
            }
        }

        report_progress(0.85f, "Writing boot-linked.bin...");

        // ---- 5. Build segments list for BBPROBE5 ----
        struct Seg { uint64_t address, size, flags; };
        std::vector<Seg> segments;
        for (const auto& p : eboot_loads) {
            segments.push_back({p.vaddr, p.memsz, p.flags & 7});
        }
        for (const auto& mod : mods) {
            for (const auto& p : mod.loads) {
                segments.push_back({mod.base_addr + p.vaddr, p.memsz, p.flags & 7});
            }
        }

        // ---- 6. Write boot-linked.bin (BBPROBE5) ----
        fs::path boot_path = output_dir / "boot-linked.bin";
        std::ofstream fout(boot_path, std::ios::binary);
        if (!fout) {
            result.error = "cannot open boot-linked.bin for writing";
            return result;
        }

        auto write_u64 = [&](uint64_t v) {
            fout.write(reinterpret_cast<const char*>(&v), 8);
        };

        // Header: magic + 6 u64 (size, entry, ns, nr, ni, flags)
        fout.write("BBPROBE5", 8);
        write_u64(static_cast<uint64_t>(image.size()));
        write_u64(eboot.entry_point);
        write_u64(static_cast<uint64_t>(segments.size()));
        write_u64(static_cast<uint64_t>(bb_relocs.size()));
        write_u64(static_cast<uint64_t>(import_names.size()));
        write_u64(1);  // capabilities (libc _init_env is RET)

        // procparam vaddr
        write_u64(procparam_vaddr);

        // main TLS: vaddr, filesz, memsz, align
        write_u64(main_tls_vaddr);
        write_u64(main_tls_filesz);
        write_u64(main_tls_memsz);
        write_u64(main_tls_align);

        // Module count (PRX modules only, matching PC)
        write_u64(static_cast<uint64_t>(mods.size()));

        // Module metadata (7 u64 each: base, size, init, tls_addr, tls_memsz, tls_filesz, tls_module)
        for (const auto& mod : mods) {
            write_u64(mod.base_addr);
            write_u64(mod.size);
            write_u64(mod.entry_point);
            write_u64(mod.tls_vaddr);
            write_u64(mod.tls_memsz);
            write_u64(mod.tls_filesz);
            write_u64(static_cast<uint64_t>(mod.tls_module));
        }

        // Bindings count + bindings (3 u64 each: import_index, address, kind)
        write_u64(static_cast<uint64_t>(bindings.size()));
        for (const auto& b : bindings) {
            write_u64(b.import_index);
            write_u64(b.address);
            write_u64(b.kind);
        }

        // Segments (3 u64 each: address, size, flags)
        for (const auto& s : segments) {
            write_u64(s.address);
            write_u64(s.size);
            write_u64(s.flags);
        }

        // Import names (128 bytes each, NUL-terminated)
        for (const auto& name : import_names) {
            char buf[128] = {0};
            size_t len = std::min(name.size(), sizeof(buf) - 1);
            std::memcpy(buf, name.data(), len);
            fout.write(buf, 128);
        }

        // Relocations (4 u64 each: target, kind, value, addend)
        for (const auto& r : bb_relocs) {
            write_u64(r.target);
            write_u64(r.kind);
            write_u64(r.value);
            write_u64(static_cast<uint64_t>(r.addend));
        }

        // Image bytes
        fout.write(reinterpret_cast<const char*>(image.data()), image.size());
        fout.close();

        report_progress(0.9f, "Writing content.bin...");

        // ---- 7. Write content.bin (BBCONT01) ----
        fs::path param_sfo = game_dir / "sce_sys" / "param.sfo";
        if (fs::exists(param_sfo)) {
            std::vector<uint8_t> sfo_data;
            {
                std::ifstream f(param_sfo, std::ios::binary);
                f.seekg(0, std::ios::end);
                sfo_data.resize(f.tellg());
                f.seekg(0);
                f.read(reinterpret_cast<char*>(sfo_data.data()), sfo_data.size());
            }
            SfoData sfo;
            if (ParseSfo(sfo_data, sfo)) {
                fs::path content_path = output_dir / "content.bin";
                std::ofstream cout(content_path, std::ios::binary);
                if (cout) {
                    cout.write("BBCONT01", 8);
                    uint32_t sku = 3;  // full
                    uint32_t p1 = sfo.user_params.count("USER_DEFINED_PARAM_1") ? sfo.user_params["USER_DEFINED_PARAM_1"] : 0;
                    uint32_t p2 = sfo.user_params.count("USER_DEFINED_PARAM_2") ? sfo.user_params["USER_DEFINED_PARAM_2"] : 0;
                    uint32_t p3 = sfo.user_params.count("USER_DEFINED_PARAM_3") ? sfo.user_params["USER_DEFINED_PARAM_3"] : 0;
                    uint32_t p4 = sfo.user_params.count("USER_DEFINED_PARAM_4") ? sfo.user_params["USER_DEFINED_PARAM_4"] : 0;
                    cout.write(reinterpret_cast<const char*>(&sku), 4);
                    cout.write(reinterpret_cast<const char*>(&p1), 4);
                    cout.write(reinterpret_cast<const char*>(&p2), 4);
                    cout.write(reinterpret_cast<const char*>(&p3), 4);
                    cout.write(reinterpret_cast<const char*>(&p4), 4);
                    cout.close();
                }
            }
        }

        report_progress(1.0f, "Done.");

        result.success = true;
        result.boot_image_path = boot_path.string();
        result.content_image_path = (output_dir / "content.bin").string();
        result.image_size = image.size();
        result.entry_point = eboot.entry_point;

    } catch (const std::exception& e) {
        result.error = std::string("Exception: ") + e.what();
    } catch (...) {
        result.error = "Unknown error";
    }
    return result;
}

}  // namespace sotc::loader