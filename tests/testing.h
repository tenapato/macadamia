// SPDX-License-Identifier: GPL-2.0-or-later
// A tiny assertion harness: the host tests have no external dependency.
#pragma once

#include <cstdio>
#include <string>

namespace sotc_test {

inline int g_checks = 0;
inline int g_failures = 0;
inline const char* g_case = "";

inline void BeginCase(const char* name) {
    g_case = name;
}

inline void Report(bool ok, const char* expr, const char* file, int line, const std::string& extra = {}) {
    ++g_checks;
    if (ok) return;
    ++g_failures;
    std::printf("  FAIL %s\n       %s:%d: %s%s%s\n", g_case, file, line, expr, extra.empty() ? "" : " -- ",
                extra.c_str());
}

}  // namespace sotc_test

#define CHECK(expr) ::sotc_test::Report(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define CHECK_MSG(expr, msg) ::sotc_test::Report(static_cast<bool>(expr), #expr, __FILE__, __LINE__, (msg))
#define CHECK_EQ(a, b) ::sotc_test::Report((a) == (b), #a " == " #b, __FILE__, __LINE__)
