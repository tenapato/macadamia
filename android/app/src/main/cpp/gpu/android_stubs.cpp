// SPDX-License-Identifier: GPL-2.0-or-later
// sotc-android: stand-ins for the parts of the GPU library left out of the Android build
// (see docs/PLANO.md, "M4"): DLSS frame generation / super resolution (NVIDIA only), FSR 3
// frame generation, and the BPE heap guard that SotC-PC's probe.c installs with an int3 on x86.
#include "video_core/renderer_vulkan/vk_dlssg.h"
#include "video_core/renderer_vulkan/vk_fsrfg.h"

// sotc-android (09/12, MEMORIA-QUEDAS 6m): the BPE heap guard (#146) was off on Android, and long
// sessions died in BPE JobWorkerTh on zeroed heap objects. probe.c finds the heap with an int3 on
// its free function; here the heap comes from the engine's heap table (image+0x2dfaab0): the entry
// with the largest size in [16 MiB, 4 GiB) at +0x30. SOTC_HEAP_GUARD=0 leaves it off.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/uio.h>
#include <unistd.h>
#include <android/log.h>

static std::atomic<uintptr_t> sotc_image{0};
static std::atomic<uintptr_t> sotc_heap{0};

extern "C" void sotc_set_image_base(uintptr_t image) {
    sotc_image.store(image);
}

static bool SafeRead(uintptr_t addr, void* out, size_t size) {
    iovec local{out, size};
    iovec remote{reinterpret_cast<void*>(addr), size};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(size);
}

static constexpr uintptr_t kHeapFree = 0x495e0, kHeapTable = 0x2dfaab0;

extern "C" uintptr_t runtime_sotc_heap(void) {
    if (const uintptr_t h = sotc_heap.load(std::memory_order_relaxed)) {
        return h;
    }
    static const bool enabled = [] {
        const char* v = std::getenv("SOTC_HEAP_GUARD");
        return !(v && v[0] == '0');
    }();
    const uintptr_t image = sotc_image.load(std::memory_order_relaxed);
    if (!enabled || !image) {
        return 0;
    }
    static std::atomic<bool> bad_image{false};
    if (bad_image.load(std::memory_order_relaxed)) {
        return 0;
    }
    static const unsigned char expected[8] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56};
    unsigned char code[8]{};
    if (!SafeRead(image + kHeapFree, code, sizeof(code)) || std::memcmp(code, expected, sizeof(code))) {
        bad_image.store(true);
        __android_log_print(ANDROID_LOG_WARN, "SotC-RT", "SOTC heap guard: unknown eboot, guard off");
        return 0;
    }
    uintptr_t table[48]{};
    if (!SafeRead(image + kHeapTable, table, sizeof(table))) {
        return 0;
    }
    uintptr_t best = 0;
    uint64_t best_size = 0;
    for (uintptr_t heap : table) {
        if (heap < 0x10000 || heap >= 0x10000000000ull) {
            continue;
        }
        uint64_t size = 0;
        if (SafeRead(heap + 0x30, &size, sizeof(size)) && size >= 0x1000000 && size < 0x100000000ull &&
            size > best_size) {
            best = heap;
            best_size = size;
        }
    }
    if (best) {
        uintptr_t expected_zero = 0;
        if (sotc_heap.compare_exchange_strong(expected_zero, best)) {
            __android_log_print(ANDROID_LOG_INFO, "SotC-RT", "SOTC heap guard: BPE heap %#lx (%llu MiB) from the heap table",
                                static_cast<unsigned long>(best), static_cast<unsigned long long>(best_size >> 20));
        }
    }
    return sotc_heap.load(std::memory_order_relaxed);
}
extern "C" uintptr_t runtime_sotc_heap_table(void) {
    return runtime_sotc_heap() ? sotc_image.load(std::memory_order_relaxed) + kHeapTable : 0;
}

namespace Core::Loader {
class SymbolsResolver;
}
namespace Libraries::AvPlayer {
// No FFmpeg yet: the AvPlayer symbols are not registered, so its imports stop the guest.
void RegisterLib(Core::Loader::SymbolsResolver*) {}
}  // namespace Libraries::AvPlayer

namespace Vulkan::Dlssg {
PFN_vkGetInstanceProcAddr LoadInterposer() {
    return nullptr;
}
void OnDeviceCreated(const Instance&) {}
bool CapturingInputs() {
    return false;
}
bool CameraLogOnly() {
    return false;
}
void NoteCamera(const AmdGpu::Regs&, u32) {}
void NoteDraw(const AmdGpu::Regs&, u32, VideoCore::ImageId, VideoCore::ImageId, VideoCore::TextureCache&, Runtime&,
              Scheduler&) {}
bool SuperResolution() {
    return false;
}
bool SuperResolutionUpscaling() {
    return false;
}
void NoteHdrCurve(float) {}
void NoteVignette(const float*) {}
void NoteComposite(VideoCore::ImageId, VideoCore::ImageId, VideoCore::TextureCache&) {}
bool UiTarget(VAddr, u32, u32, u32&, u32&) {
    return false;
}
void NoteUiShadow(vk::Image, u32, u32) {}
void AfterPresent(u32) {}
bool Enabled() {
    return false;
}
bool WantsImmediatePresent() {
    return false;
}
void PrepareInputs(u32, vk::CommandBuffer, VideoCore::TextureCache&, Runtime&, u32, u32) {}
void NoteHudless(u32, vk::Image, vk::ImageView, vk::Format, u32, u32) {}
bool SuperResolutionAvailable() {
    return false;
}
void SetHdr(bool) {}
float HdrCurve() {
    return 0.0f;
}
bool CompareMode() {
    return false;
}
const char* ModeName() {
    return "off";
}
void ToggleSuperResolution() {}
bool Vignette(float*) {
    return false;
}
Upscaled Upscale(u32, Scheduler&, VideoCore::TextureCache&, Runtime&, u32, u32) {
    return {};
}
void FrameSubmitted(u32) {}
void NoInputs(u32) {}
void BeforePresent(u32, vk::Rect2D, vk::Extent2D) {}
void Suspend() {}
}  // namespace Vulkan::Dlssg

namespace Vulkan::FsrFg {
void Init(const Instance&) {}
bool Supported() {
    return false;
}
void ConvertDepth(u32, vk::CommandBuffer, vk::ImageView, u32, u32, bool) {}
void NoDepth(u32) {}
void NoteGameFrame() {}
vk::Image Generate(vk::CommandBuffer, u32, vk::Image, u32, u32, vk::Image) {
    return {};
}
void Submitted(Scheduler&, u64) {}
void WaitForGameFrame() {}
void NotePresent() {}
}  // namespace Vulkan::FsrFg
