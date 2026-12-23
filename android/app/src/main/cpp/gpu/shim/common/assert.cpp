// bbport: GPU-side assertion failures stop the port with exit code 23.
#include "common/assert.h"
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include "common/assert_scope.h"
#include "common/logging/log.h"

extern "C" __attribute__((weak)) void sotc_drain_log(void);  // main.cpp

thread_local bool Common::g_assert_throws = false;

void assert_fail_impl() {
    if (Common::g_assert_throws) {
        throw Common::AssertFailure{};
    }
    std::fflush(stdout);
    std::fputs("STOP: GPU library assertion failed (see GPU log above)\n", stderr);
    if (sotc_drain_log) sotc_drain_log();
    std::_Exit(23);
}

[[noreturn]] void unreachable_impl() {
    assert_fail_impl();
    throw std::runtime_error("Unreachable code");
}

void assert_fail_debug_msg(const char* msg) {
    LOG_CRITICAL(Debug, "Assertion Failed!\n{}", msg);
    assert_fail_impl();
}
