// SPDX-License-Identifier: GPL-2.0-or-later
// sotc-android: ADPF performance hint (APerformanceHint, Android 13+).
//
// In game the CPU cores ran at ~2.2 GHz of 3.5-4.3 GHz while the draw thread was the limit: the
// governor saw no reason to raise them. A hint session tells it the target frame time and, every
// frame, the time a frame really took; when frames run over the target it raises the clocks of
// the session's threads. The session covers the GPU threads (draw, command processor, recorder)
// and the game's job workers, found by name after the first seconds of play.
// SOTC_PERF_HINT=0 turns it off; SOTC_PERF_HINT_MS sets the target (default 33, i.e. 30 FPS).
#pragma once

#ifdef __ANDROID__
#include <dirent.h>
#include <dlfcn.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace SotcPerfHint {

struct Api {
    void* (*get_manager)() = nullptr;
    void* (*create_session)(void*, const int32_t*, size_t, int64_t) = nullptr;
    int (*report_actual)(void*, int64_t) = nullptr;
    bool ok = false;
};

inline Api& LoadApi() {
    static Api api = [] {
        Api a;
        void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) {
            return a;
        }
        a.get_manager = reinterpret_cast<void* (*)()>(dlsym(lib, "APerformanceHint_getManager"));
        a.create_session = reinterpret_cast<void* (*)(void*, const int32_t*, size_t, int64_t)>(
            dlsym(lib, "APerformanceHint_createSession"));
        a.report_actual = reinterpret_cast<int (*)(void*, int64_t)>(
            dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
        a.ok = a.get_manager && a.create_session && a.report_actual;
        return a;
    }();
    return api;
}

/// The process's threads whose name contains one of the given parts.
inline std::vector<int32_t> FindThreads() {
    static const char* const kNames[] = {"GpuDraw", "GpuComm", "GpuReco", "JobWorker"};
    std::vector<int32_t> tids;
    DIR* dir = opendir("/proc/self/task");
    if (!dir) {
        return tids;
    }
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] == '.') {
            continue;
        }
        char path[64], name[32] = {};
        std::snprintf(path, sizeof(path), "/proc/self/task/%s/comm", e->d_name);
        if (FILE* f = std::fopen(path, "r")) {
            if (std::fgets(name, sizeof(name), f)) {
                for (const char* part : kNames) {
                    if (std::strstr(name, part)) {
                        tids.push_back(static_cast<int32_t>(std::atoi(e->d_name)));
                        break;
                    }
                }
            }
            std::fclose(f);
        }
    }
    closedir(dir);
    return tids;
}

/// Called once per flip (VideoOutDriver::Flip).
inline void Frame() {
    using Clock = std::chrono::steady_clock;
    static const bool on = [] {
        const char* v = std::getenv("SOTC_PERF_HINT");
        return !v || v[0] != '0';
    }();
    if (!on) {
        return;
    }
    static const int64_t target_ns = [] {
        const char* v = std::getenv("SOTC_PERF_HINT_MS");
        const long ms = v ? std::strtol(v, nullptr, 10) : 33;
        return static_cast<int64_t>(ms > 0 ? ms : 33) * 1000000;
    }();
    static void* session = nullptr;
    static bool tried = false;
    static Clock::time_point first = Clock::now(), last = first;
    static unsigned frames = 0;
    const auto now = Clock::now();
    const int64_t frame_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count();
    last = now;
    ++frames;
    if (!session) {
        // Wait for the game's threads to exist (job workers start with the world).
        if (tried || now - first < std::chrono::seconds(20) || frames < 100) {
            return;
        }
        tried = true;
        Api& api = LoadApi();
        if (!api.ok) {
            std::fprintf(stderr, "SOTC PERF HINT: APerformanceHint unavailable\n");
            return;
        }
        const std::vector<int32_t> tids = FindThreads();
        void* manager = tids.empty() ? nullptr : api.get_manager();
        session = manager ? api.create_session(manager, tids.data(), tids.size(), target_ns) : nullptr;
        std::fprintf(stderr, "SOTC PERF HINT: %s, %zu threads, target %lld ms\n",
                     session ? "session on" : "no session", tids.size(),
                     static_cast<long long>(target_ns / 1000000));
        return;
    }
    if (frame_ns > 0 && frame_ns < 1000000000) {
        LoadApi().report_actual(session, frame_ns);
    }
}

} // namespace SotcPerfHint
#else
namespace SotcPerfHint {
inline void Frame() {}
} // namespace SotcPerfHint
#endif
