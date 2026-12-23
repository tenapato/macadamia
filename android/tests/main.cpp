// SPDX-License-Identifier: GPL-2.0-or-later
#include "testing.h"

void RunBootImageTests();
void RunSotcModesTests();
void RunImportTableTests();
void RunTouchControlsTests();

int main() {
    RunBootImageTests();
    RunSotcModesTests();
    RunImportTableTests();
    RunTouchControlsTests();
    std::printf("%d checks, %d failure(s)\n", sotc_test::g_checks, sotc_test::g_failures);
    return sotc_test::g_failures ? 1 : 0;
}
