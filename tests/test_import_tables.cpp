// SPDX-License-Identifier: GPL-2.0-or-later
// The NID -> symbol table exists twice: the runtime's copy (vendored from SotC-PC) and the
// loader's. They have to agree, otherwise an import resolves to one name in the logs and
// another in the loader.
#include "testing.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using Entry = std::pair<std::string, std::string>;

std::filesystem::path FindRepoRoot() {
    std::vector<std::filesystem::path> candidates;
#ifdef SOTC_REPO_ROOT
    candidates.emplace_back(SOTC_REPO_ROOT);
#endif
    const std::filesystem::path here = std::filesystem::path(__FILE__).parent_path();
    if (!here.empty()) candidates.push_back(here.parent_path());
    candidates.emplace_back(".");
    candidates.emplace_back("..");
    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate / "app/src/main/cpp/runtime/import_names.inc")) return candidate;
    }
    return {};
}

std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream out;
    out << f.rdbuf();
    return out.str();
}

// The table is a list of {"nid", "symbol"} pairs.
std::vector<Entry> Parse(const std::string& text) {
    std::vector<Entry> out;
    size_t pos = 0;
    while (true) {
        const size_t start = text.find("{\"", pos);
        if (start == std::string::npos) break;
        const size_t mid = text.find("\",\"", start);
        if (mid == std::string::npos) break;
        const size_t end = text.find("\"}", mid);
        if (end == std::string::npos) break;
        out.push_back({text.substr(start + 2, mid - (start + 2)), text.substr(mid + 3, end - (mid + 3))});
        pos = end + 2;
    }
    return out;
}

}  // namespace

void RunImportTableTests() {
    sotc_test::BeginCase("import tables");

    const std::filesystem::path root = FindRepoRoot();
    CHECK_MSG(!root.empty(), "the repository root was not found (SOTC_REPO_ROOT or __FILE__)");
    if (root.empty()) return;

    const std::string runtime = ReadFile(root / "app/src/main/cpp/runtime/import_names.inc");
    const std::string loader = ReadFile(root / "app/src/main/cpp/loader/import_names.inc");
    CHECK(!runtime.empty());
    CHECK(!loader.empty());

    const std::vector<Entry> runtime_entries = Parse(runtime);
    const std::vector<Entry> loader_entries = Parse(loader);

    CHECK_MSG(runtime_entries.size() > 500, "the runtime's table looks truncated");
    CHECK_MSG(runtime_entries.size() == loader_entries.size(), "the two tables have a different number of entries");

    // The two tables must be the same: the runtime's is vendored from SotC-PC and the loader's
    // is the copy that follows it.
    for (size_t i = 0; i < runtime_entries.size() && i < loader_entries.size(); ++i) {
        if (runtime_entries[i] != loader_entries[i]) {
            CHECK_MSG(false, "the tables differ at entry " + std::to_string(i) + ": " + runtime_entries[i].first +
                                 " (" + runtime_entries[i].second + ") against " + loader_entries[i].first + " (" +
                                 loader_entries[i].second + ")");
            break;
        }
    }

    // The NIDs are 11 characters of the PS4 alphabet, and no symbol appears twice.
    std::vector<std::string> nids;
    std::vector<std::string> symbols;
    for (const auto& [nid, symbol] : runtime_entries) {
        nids.push_back(nid);
        symbols.push_back(symbol);
        CHECK_MSG(nid.size() == 11, "the NID " + nid + " does not have 11 characters");
        CHECK_MSG(!symbol.empty(), "the NID " + nid + " has no symbol");
        for (char c : nid)
            CHECK_MSG(std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-',
                      std::string("the NID ") + nid + " has an unexpected character");
    }

    std::vector<std::string> sorted_nids = nids;
    std::sort(sorted_nids.begin(), sorted_nids.end());
    CHECK_MSG(std::adjacent_find(sorted_nids.begin(), sorted_nids.end()) == sorted_nids.end(),
              "the table has a repeated NID");

    std::vector<std::string> sorted_symbols = symbols;
    std::sort(sorted_symbols.begin(), sorted_symbols.end());
    CHECK_MSG(std::adjacent_find(sorted_symbols.begin(), sorted_symbols.end()) == sorted_symbols.end(),
              "the table maps two NIDs to the same symbol");
}
