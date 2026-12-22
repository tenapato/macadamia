// SPDX-License-Identifier: GPL-2.0-or-later
// The boot image reader maps the game's own data into the process, so every bound it checks is
// a check worth keeping: these tests build the image format by hand and make sure a malformed
// one is refused.
#include "testing.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "loader/boot_image.h"

namespace {

using sotc::loader::BootImage;

// The format written by SotC-PC's scripts/link_modules.py, as read by BootImage::Parse.
struct Spec {
    std::string magic = "BBPROBE5";
    uint64_t size = 0x4000;
    uint64_t entry = 0x200;
    uint64_t segments = 1;
    uint64_t relocs = 1;
    uint64_t imports = 2;
    uint64_t capabilities = 0;
    uint64_t procparam = 0x100;
    uint64_t tls_vaddr = 0x400, tls_filesz = 0x100, tls_memsz = 0x200, tls_align = 16;
    uint64_t module_count = 1;
    std::vector<std::array<uint64_t, 7>> modules = {{{0, 0x4000, 0x300, 0, 0, 0, 0}}};
    uint64_t bindings = 1;
    std::vector<std::array<uint64_t, 3>> native_bindings = {{{0, 0x500, 1}}};
    std::vector<std::array<uint64_t, 3>> segment_table = {{{0, 0x4000, 7}}};
    std::vector<std::string> names = {"test.import.one", "test.import.two"};
    std::vector<std::array<uint64_t, 4>> relocation_table = {{{0x100, 0, 0, 0}}};
    uint64_t image_bytes = 0x4000;  // bytes of the memory image appended at the end
    uint64_t truncate_to = 0;       // 0 = keep everything
};

void PutU64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(v >> (i * 8)));
}

std::vector<uint8_t> Build(const Spec& s) {
    std::vector<uint8_t> out;
    out.insert(out.end(), s.magic.begin(), s.magic.end());
    PutU64(out, s.size);
    PutU64(out, s.entry);
    PutU64(out, s.segments);
    PutU64(out, s.relocs);
    PutU64(out, s.imports);
    PutU64(out, s.capabilities);
    PutU64(out, s.procparam);
    PutU64(out, s.tls_vaddr);
    PutU64(out, s.tls_filesz);
    PutU64(out, s.tls_memsz);
    PutU64(out, s.tls_align);
    PutU64(out, s.module_count);
    // Only the entries the counts announce: the reader stops there, and the rest of the file
    // would shift.
    for (uint64_t i = 0; i < s.module_count && i < s.modules.size(); ++i)
        for (uint64_t v : s.modules[i]) PutU64(out, v);
    PutU64(out, s.bindings);
    for (uint64_t i = 0; i < s.bindings && i < s.native_bindings.size(); ++i)
        for (uint64_t v : s.native_bindings[i]) PutU64(out, v);
    for (uint64_t i = 0; i < s.segments && i < s.segment_table.size(); ++i)
        for (uint64_t v : s.segment_table[i]) PutU64(out, v);
    for (uint64_t i = 0; i < s.imports; ++i) {
        char buf[128] = {};
        if (i < s.names.size()) {
            const size_t len = s.names[i].size() < 127 ? s.names[i].size() : 127;
            std::memcpy(buf, s.names[i].data(), len);
        }
        out.insert(out.end(), buf, buf + 128);
    }
    for (uint64_t i = 0; i < s.relocs && i < s.relocation_table.size(); ++i)
        for (uint64_t v : s.relocation_table[i]) PutU64(out, v);
    out.insert(out.end(), static_cast<size_t>(s.image_bytes), 0);
    if (s.truncate_to) out.resize(static_cast<size_t>(s.truncate_to));
    return out;
}

std::string WriteTemp(const std::vector<uint8_t>& bytes, const char* name) {
    const std::string path = std::string("sotc_test_") + name;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    f.close();
    return path;
}

// Parses the image and expects it to be refused with the given message.
void ExpectError(const Spec& spec, const char* name, const char* expected) {
    const std::string path = WriteTemp(Build(spec), name);
    BootImage image;
    std::string error;
    const bool ok = image.Parse(path, &error);
    std::remove(path.c_str());
    CHECK_MSG(!ok, std::string("expected a refusal: ") + name);
    CHECK_MSG(error.find(expected) != std::string::npos,
              std::string("expected \"") + expected + "\", got \"" + error + "\"");
}

}  // namespace

void RunBootImageTests() {
    sotc_test::BeginCase("boot image");

    // A well formed image is accepted and describes what was written.
    {
        const std::string path = WriteTemp(Build(Spec{}), "valid.bin");
        BootImage image;
        std::string error;
        CHECK_MSG(image.Parse(path, &error), error);
        CHECK_EQ(image.size, 0x4000u);
        CHECK_EQ(image.entry, 0x200u);
        CHECK_EQ(image.modules.size(), 1u);
        CHECK_EQ(image.segments.size(), 1u);
        CHECK_EQ(image.names.size(), 2u);
        CHECK_EQ(image.relocs.size(), 1u);
        CHECK_EQ(image.binding_address.size(), 2u);
        CHECK_EQ(image.binding_address[0], 0x500u);
        CHECK_EQ(image.binding_kind[0], 1u);
        CHECK(image.Mapped(0x100, 64));
        CHECK(image.Executable(0x200));
        CHECK(!image.Executable(0x5000));
        // A read that would cross the end of the segment must not be accepted.
        CHECK(!image.Mapped(0x3ff0, 0x100));
        CHECK(image.Mapped(0x3f00, 0x100));
        std::remove(path.c_str());
    }

    // A file that is not there.
    {
        BootImage image;
        std::string error;
        CHECK(!image.Parse("sotc_test_missing_file.bin", &error));
        CHECK(error.find("cannot open") != std::string::npos);
    }

    Spec spec;

    spec = Spec{};
    spec.magic = "NOTPROBE";
    ExpectError(spec, "magic.bin", "not a BBPROBE5 boot image");

    spec = Spec{};
    spec.capabilities = 2;
    ExpectError(spec, "capabilities.bin", "unknown runtime capabilities");

    spec = Spec{};
    spec.size = 0;
    ExpectError(spec, "size0.bin", "boot file limits exceeded");

    spec = Spec{};
    spec.entry = 0x4000;
    ExpectError(spec, "entry.bin", "boot file limits exceeded");

    spec = Spec{};
    spec.size = 1024ull * 1024 * 1024;
    ExpectError(spec, "sizebig.bin", "boot file limits exceeded");

    spec = Spec{};
    spec.module_count = 0;
    ExpectError(spec, "modules.bin", "invalid module count");

    spec = Spec{};
    spec.modules = {{{0x4000, 0x10, 0x4010, 0, 0, 0, 0}}};
    ExpectError(spec, "modulebase.bin", "invalid linked module metadata");

    spec = Spec{};
    spec.tls_filesz = 0x300;
    spec.tls_memsz = 0x200;
    ExpectError(spec, "tls.bin", "invalid eboot TLS metadata");

    spec = Spec{};
    spec.tls_align = 3;
    ExpectError(spec, "tlsalign.bin", "invalid eboot TLS metadata");

    spec = Spec{};
    spec.bindings = 3;
    ExpectError(spec, "bindings.bin", "invalid binding count");

    spec = Spec{};
    spec.native_bindings = {{{5, 0x500, 1}}};
    ExpectError(spec, "bindindex.bin", "invalid native binding");

    spec = Spec{};
    spec.native_bindings = {{{0, 0x9000, 1}}};
    ExpectError(spec, "bindaddr.bin", "invalid native binding");

    spec = Spec{};
    spec.native_bindings = {{{0, 0x500, 3}}};
    ExpectError(spec, "bindkind.bin", "invalid native binding");

    spec = Spec{};
    spec.segment_table = {{{0x100, 0x3f00, 7}}};
    ExpectError(spec, "segalign.bin", "bad segment");

    spec = Spec{};
    spec.segment_table = {{{0, 0x4000, 8}}};
    ExpectError(spec, "segflags.bin", "bad segment");

    spec = Spec{};
    spec.relocation_table = {{{0x9000, 0, 0, 0}}};
    ExpectError(spec, "reloc.bin", "bad relocation");

    spec = Spec{};
    spec.relocation_table = {{{0x100, 3, 0, 0}}};
    ExpectError(spec, "relockind.bin", "bad relocation");

    spec = Spec{};
    spec.relocation_table = {{{0x100, 0, 0, 8}}};
    ExpectError(spec, "relocaddend.bin", "bad relocation");

    // Cut in the middle of the header.
    spec = Spec{};
    spec.truncate_to = 160;
    ExpectError(spec, "truncated.bin", "truncated boot image header");

    // The memory image at the end is short.
    spec = Spec{};
    spec.image_bytes = 0x4000 - 8;
    ExpectError(spec, "shortimage.bin", "incorrect memory image size");

    // The module's entry point is not executable.
    spec = Spec{};
    spec.segment_table = {{{0, 0x4000, 4}}};
    ExpectError(spec, "noexec.bin", "module init is not executable");

    // The entry point is outside the executable segment.
    spec = Spec{};
    spec.segments = 2;
    spec.segment_table = {{{0, 0x1000, 1}, {0x1000, 0x3000, 4}}};
    spec.entry = 0x2000;
    ExpectError(spec, "entryexec.bin", "entry is not executable");

    // The procparam is not mapped.
    spec = Spec{};
    spec.procparam = 0x5000;
    ExpectError(spec, "procparam.bin", "unmapped procparam");
}
