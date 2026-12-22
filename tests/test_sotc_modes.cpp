// SPDX-License-Identifier: GPL-2.0-or-later
// The mode patches are hand-written tables of addresses and byte patterns: a wrong address, or
// a pattern that no longer matches the game, writes the wrong code into the image. Nothing in
// the compiler checks that, so the tables are checked here, together with the behaviour on a
// fake image.
#include "testing.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

// The tables live in an anonymous namespace, so the implementation is included to reach them.
#include "sotc_modes.cpp"

namespace {

void* g_fps_slot = nullptr;
uintptr_t g_release_site = 0;

void SetEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value)
        setenv(name, value, 1);
    else
        unsetenv(name);
#endif
}

void ClearEnv() {
    for (const char* name :
         {"SOTC_MODES", "SOTC_CVARS", "SOTC_RENDER", "SOTC_BACHATA_PERF", "SOTC_NEO", "SOTC_POOL_RESERVE"})
        SetEnv(name, nullptr);
}

bool IsHex(const std::string& s) {
    if (s.size() % 2) return false;
    for (char c : s)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

std::vector<uint8_t> HexBytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
        const char b[3] = {hex[i], hex[i + 1], 0};
        out.push_back(static_cast<uint8_t>(std::strtoul(b, nullptr, 16)));
    }
    return out;
}

void Put(std::vector<uint8_t>& image, uint64_t address, const std::string& hex) {
    const std::vector<uint8_t> data = HexBytes(hex);
    std::memcpy(image.data() + (address - sotc::loader::kBase), data.data(), data.size());
}

std::string BytesAt(const std::vector<uint8_t>& image, uint64_t address, size_t count) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    const uint8_t* at = image.data() + (address - sotc::loader::kBase);
    for (size_t i = 0; i < count; ++i) {
        out += digits[at[i] >> 4];
        out += digits[at[i] & 0xf];
    }
    return out;
}

constexpr size_t kImageSize = 0x4000000;  // the eboot image is bigger than this
constexpr size_t kCmdlineSize = 16384;    // the engine command line area

// A fake image holding the bytes the tables expect: the version checks, the patch sites, the
// render sites and the call sites of the Bachata patches (its code caves stay zeroed).
std::vector<uint8_t> MakeImage() {
    std::vector<uint8_t> image(kImageSize + kCmdlineSize, 0);
    for (const auto& v : sotc::loader::kVersionChecks) Put(image, v.address, v.original);
    Put(image, sotc::loader::kPoolFix.address, sotc::loader::kPoolFix.original);
    for (const auto& m : sotc::loader::Modes())
        for (const auto& p : m.patches) Put(image, p.address, p.original);
    for (const auto& s : sotc::loader::kRenderSites) Put(image, s.address, s.original);
    for (const auto& e : sotc::loader::BachataEffects())
        for (const auto& call : e.calls) Put(image, call.address, call.original);
    return image;
}

void Apply(std::vector<uint8_t>& image, std::string* log) {
    sotc::loader::ApplySotcModes(image.data(), kImageSize, image.data() + kImageSize, kCmdlineSize, log);
}

std::string CommandLine(const std::vector<uint8_t>& image) {
    return std::string(reinterpret_cast<const char*>(image.data() + kImageSize));
}

void CheckTables() {
    sotc_test::BeginCase("sotc modes tables");

    for (const auto& mode : sotc::loader::Modes()) {
        for (const auto& p : mode.patches) {
            CHECK_MSG(IsHex(p.original), std::string(mode.name) + ": the original is not hex");
            CHECK_MSG(IsHex(p.bytes), std::string(mode.name) + ": the bytes are not hex");
            CHECK_MSG(HexBytes(p.bytes).size() <= HexBytes(p.original).size(),
                      std::string(mode.name) + ": the patch writes more bytes than it replaces");
            CHECK_MSG(p.address >= sotc::loader::kBase,
                      std::string(mode.name) + ": the address is below the image base");
            CHECK_MSG(p.address - sotc::loader::kBase + HexBytes(p.bytes).size() <= kImageSize,
                      std::string(mode.name) + ": the patch is past the end of the image");
        }
        // The patches of one mode must not write over each other.
        std::vector<std::pair<uint64_t, uint64_t>> spans;
        for (const auto& p : mode.patches) spans.push_back({p.address, p.address + HexBytes(p.original).size()});
        std::sort(spans.begin(), spans.end());
        for (size_t i = 1; i < spans.size(); ++i)
            CHECK_MSG(spans[i - 1].second <= spans[i].first, std::string(mode.name) + ": two patches overlap");
    }

    CHECK_MSG(IsHex(sotc::loader::kPoolFix.original), "pool fix: the original is not hex");
    CHECK_MSG(IsHex(sotc::loader::kPoolFix.bytes), "pool fix: the bytes are not hex");
    CHECK_MSG(HexBytes(sotc::loader::kPoolFix.bytes).size() <= HexBytes(sotc::loader::kPoolFix.original).size(),
              "pool fix: the patch writes more bytes than it replaces");

    for (const auto& v : sotc::loader::kVersionChecks) {
        CHECK_MSG(IsHex(v.original), "version check: the original is not hex");
        CHECK_MSG(v.address >= sotc::loader::kBase, "version check: the address is below the image base");
    }

    std::vector<uint64_t> render_addresses;
    for (const auto& s : sotc::loader::kRenderSites) {
        CHECK_MSG(IsHex(s.original), "render site: the original is not hex");
        CHECK_MSG(s.address >= sotc::loader::kBase, "render site: the address is below the image base");
        CHECK_MSG(HexBytes(s.original).size() >= 4, "render site: the original is too short for an immediate");
        const std::string kind = s.kind;
        CHECK_MSG(kind == "W" || kind == "H" || kind == "P" || kind == "w" || kind == "h" || kind == "w2" ||
                      kind == "h2" || kind == "a" || kind == "v",
                  "render site: unknown kind " + kind);
        render_addresses.push_back(s.address);
    }
    std::sort(render_addresses.begin(), render_addresses.end());
    CHECK_MSG(std::adjacent_find(render_addresses.begin(), render_addresses.end()) == render_addresses.end(),
              "render site: two sites share an address");

    for (const auto& e : sotc::loader::BachataEffects()) {
        CHECK_MSG(e.caves.size() == e.calls.size(), std::string(e.name) + ": a cave without a call");
        for (size_t i = 0; i < e.calls.size(); ++i) {
            const auto& call = e.calls[i];
            const auto& cave = e.caves[i];
            const std::string name = e.name;
            CHECK_MSG(IsHex(call.original), name + ": the call's original is not hex");
            CHECK_MSG(IsHex(call.bytes), name + ": the call's bytes are not hex");
            CHECK_MSG(IsHex(cave.second), name + ": the cave's routine is not hex");
            CHECK_MSG(HexBytes(cave.second).size() <= 64, name + ": the cave's routine is too long");
            const std::vector<uint8_t> bytes = HexBytes(call.bytes);
            CHECK_MSG(bytes.size() == 5, name + ": the call is not a CALL rel32");
            if (bytes.size() != 5) continue;
            CHECK_MSG(bytes[0] == 0xE8, name + ": the call is not a CALL rel32");
            int32_t rel = 0;
            std::memcpy(&rel, bytes.data() + 1, 4);
            CHECK_MSG(call.address + 5 + rel == cave.first, name + ": the call does not land on its cave");
        }
    }
}

}  // namespace

extern "C" void bbgpu_set_fps_target_slot(void* slot) {
    g_fps_slot = slot;
}
extern "C" void runtime_memory_set_release_site(uintptr_t site) {
    g_release_site = site;
}

void RunSotcModesTests() {
    CheckTables();

    sotc_test::BeginCase("sotc modes");

    // A mode is applied and the log says so.
    {
        ClearEnv();
        auto image = MakeImage();
        SetEnv("SOTC_MODES", "fps60");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("Mode fps60: on") != std::string::npos);
        CHECK_EQ(BytesAt(image, 0x01390090, 3), std::string("31c0c3"));
        // The page allocator fix goes in on its own.
        CHECK_EQ(BytesAt(image, sotc::loader::kPoolFix.address, 1), std::string("41"));
    }

    // An unknown mode is ignored.
    {
        ClearEnv();
        auto image = MakeImage();
        SetEnv("SOTC_MODES", "bogus");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("Mode bogus: unknown, ignored") != std::string::npos);
    }

    // Another eboot: nothing is patched at all.
    {
        ClearEnv();
        auto image = MakeImage();
        Put(image, sotc::loader::kCmdlineLea, "488d3500000000");
        SetEnv("SOTC_MODES", "fps60");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("not EU 1.01") != std::string::npos);
        CHECK_EQ(BytesAt(image, 0x01390090, 3), std::string("ff25a2"));
    }

    // A mode whose bytes no longer match the game is refused, and the image is left alone.
    {
        ClearEnv();
        auto image = MakeImage();
        Put(image, 0x004d92b9, "cccccccccccc");
        SetEnv("SOTC_MODES", "grassbuf");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("Mode grassbuf: unexpected bytes, not applied") != std::string::npos);
        CHECK_EQ(BytesAt(image, 0x004d92b9, 3), std::string("cccccc"));
    }

    // The internal render size.
    {
        ClearEnv();
        auto image = MakeImage();
        SetEnv("SOTC_RENDER", "1280x720");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("Render size 1280x720: on") != std::string::npos);
        CHECK_EQ(BytesAt(image, 0x00495bf7, 5), std::string("b800050000"));
        CHECK_EQ(BytesAt(image, 0x00495bec, 5), std::string("b9d0020000"));
    }

    // A render size the game cannot use is ignored.
    {
        ClearEnv();
        auto image = MakeImage();
        SetEnv("SOTC_RENDER", "1279x720");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("ignored") != std::string::npos);
        CHECK_EQ(BytesAt(image, 0x00495bf7, 5), std::string("b880070000"));
    }

    // The Bachata patches: the call is redirected to its code cave.
    {
        ClearEnv();
        auto image = MakeImage();
        SetEnv("SOTC_BACHATA_PERF", "bloom");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("Bachata patch bloom: on") != std::string::npos);

        // The cave and the call come from the table: the patch has to land exactly there.
        bool found = false;
        for (const auto& effect : sotc::loader::BachataEffects()) {
            if (std::string(effect.name) != "bloom") continue;
            found = true;
            const std::string routine = effect.caves[0].second;
            CHECK_EQ(BytesAt(image, effect.caves[0].first, HexBytes(routine).size()), routine);
            CHECK_EQ(BytesAt(image, effect.calls[0].address, 5), std::string("e8f08ff100"));
        }
        CHECK(found);
    }

    // A code cave that is not empty: the patch is refused.
    {
        ClearEnv();
        auto image = MakeImage();
        Put(image, 0x0139a4f0, "ff");
        SetEnv("SOTC_BACHATA_PERF", "bloom");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("Bachata patch bloom: unexpected bytes, not applied") != std::string::npos);
        CHECK_EQ(BytesAt(image, 0x004814fb, 5), std::string("e860f8f9ff"));
    }

    // The engine command line.
    {
        ClearEnv();
        auto image = MakeImage();
        SetEnv("SOTC_CVARS", "Good=1");
        std::string log;
        Apply(image, &log);
        const std::string cmdline = CommandLine(image);
        CHECK(cmdline.rfind("+VSyncWindow=10%", 0) == 0);
        CHECK(cmdline.find("+Good=1") != std::string::npos);
    }

    // A cvar that is not NAME=VALUE is ignored. (The cvars are separated by spaces, so a name
    // with a space in it is two cvars, both of them valid.)
    {
        ClearEnv();
        auto image = MakeImage();
        SetEnv("SOTC_CVARS", "9bad=1");
        std::string log;
        Apply(image, &log);
        CHECK(log.find("not NAME=VALUE, ignored") != std::string::npos);
        CHECK(CommandLine(image).find("9bad=1") == std::string::npos);
    }

    // The engine's own 60 FPS target (fps60game) points the presenter at the game's cvar.
    {
        ClearEnv();
        auto image = MakeImage();
        SetEnv("SOTC_MODES", "fps60game");
        g_fps_slot = nullptr;
        std::string log;
        Apply(image, &log);
        CHECK(log.find("Mode fps60game: on") != std::string::npos);
        CHECK(g_fps_slot == image.data() + 0x2eed7a0 + 0x60);
    }

    // The page pool release site (T38).
    {
        ClearEnv();
        auto image = MakeImage();
        image[0x1ac7d] = 0xE8;
        g_release_site = 0;
        std::string log;
        Apply(image, &log);
        CHECK(g_release_site == reinterpret_cast<uintptr_t>(image.data() + 0x1ac82));
    }

    ClearEnv();
}
