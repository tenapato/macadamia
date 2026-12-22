// SPDX-License-Identifier: GPL-2.0-or-later
// sotc: the game's memory for the GPU in place (sotc_guest_memory.h).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/sotc_guest_memory.h"
#include "video_core/renderer_vulkan/vk_instance.h"

extern "C" const unsigned char* runtime_memory_backing_view(uint64_t* size);

namespace Vulkan::SotcGuestMemory {

namespace {

struct Chunk {
    vk::DeviceMemory memory;
    vk::Buffer buffer;
    bool failed{}; ///< refused once: not asked again
    const VideoCore::Buffer* wrapper{}; ///< GetBuffer's view of buffer, made once, never freed
    bool queued{};                      ///< handed to the importer thread
};

const Instance* g_instance{};
const u8* g_base{};
u64 g_size{};
u64 g_chunk_size{};       ///< set in Resolve() from SOTC_PC_MEMORY_CHUNK_MB (default 64)
u32 g_memory_type{};
std::mutex g_mutex;
std::vector<Chunk> g_chunks;
std::atomic<u64> g_imported_bytes{0};
bool g_enabled{};

bool Import(Chunk& chunk, u64 index) {
    const vk::Device device = g_instance->GetDevice();
    const u64 size = std::min(g_chunk_size, g_size - index * g_chunk_size);
    const vk::ImportMemoryHostPointerInfoEXT import_info{
        .handleType = vk::ExternalMemoryHandleTypeFlagBits::eHostMappedForeignMemoryEXT,
        .pHostPointer = const_cast<u8*>(g_base + index * g_chunk_size),
    };
    const auto [memory_result, memory] = device.allocateMemory(vk::MemoryAllocateInfo{
        .pNext = &import_info,
        .allocationSize = size,
        .memoryTypeIndex = g_memory_type,
    });
    if (memory_result != vk::Result::eSuccess) {
        std::fprintf(stderr, "SOTC PC memory: chunk %llu not imported (%s)\n",
                     static_cast<unsigned long long>(index), vk::to_string(memory_result).c_str());
        return false;
    }
    const vk::ExternalMemoryBufferCreateInfo external{
        .handleTypes = vk::ExternalMemoryHandleTypeFlagBits::eHostMappedForeignMemoryEXT,
    };
    const auto [buffer_result, buffer] = device.createBuffer(vk::BufferCreateInfo{
        .pNext = &external,
        .size = size,
        .usage = vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst |
                 vk::BufferUsageFlagBits::eStorageBuffer,
    });
    if (buffer_result != vk::Result::eSuccess ||
        device.bindBufferMemory(buffer, memory, 0) != vk::Result::eSuccess) {
        std::fprintf(stderr, "SOTC PC memory: chunk %llu has no buffer\n",
                     static_cast<unsigned long long>(index));
        if (buffer_result == vk::Result::eSuccess) {
            device.destroyBuffer(buffer);
        }
        device.freeMemory(memory);
        return false;
    }
    chunk.memory = memory;
    chunk.buffer = buffer;
    g_imported_bytes.fetch_add(size, std::memory_order_relaxed);
    return true;
}

} // namespace

namespace {
void QueueImport(Chunk& chunk, u64 index);
void LogWhenAllIn();
bool g_resolved{}; ///< the backing view was looked at (it exists only once the game maps memory)

void Resolve() {
    const Instance& instance = *g_instance;
    g_base = runtime_memory_backing_view(&g_size);
    if (!g_base || g_size == 0) {
        return; // not yet: the next submission looks again
    }
    g_resolved = true;
    // Chunk size from SOTC_PC_MEMORY_CHUNK_MB (default 64 MiB). Must be power of 2, 1-128 MiB.
    if (const char* v = std::getenv("SOTC_PC_MEMORY_CHUNK_MB")) {
        unsigned long mb = std::strtoul(v, nullptr, 0);
        if (mb >= 1 && mb <= 128 && (mb & (mb - 1)) == 0) {
            g_chunk_size = u64(mb) << 20;
        }
    }
    if (g_chunk_size == 0) g_chunk_size = 64ULL << 20;
    const vk::Device device = instance.GetDevice();
    const auto [properties_result, host_properties] = device.getMemoryHostPointerPropertiesEXT(
        vk::ExternalMemoryHandleTypeFlagBits::eHostMappedForeignMemoryEXT, g_base);
    if (properties_result != vk::Result::eSuccess || host_properties.memoryTypeBits == 0) {
        std::fprintf(stderr, "SOTC PC memory: the backing view cannot be imported (%s), off\n",
                     vk::to_string(properties_result).c_str());
        return;
    }
    // A host-visible, coherent type: what the GPU writes is the game's memory as soon as the
    // work is done, with no flush.
    const auto memory = instance.GetPhysicalDevice().getMemoryProperties();
    constexpr auto wanted =
        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    bool found = false;
    for (u32 i = 0; i < memory.memoryTypeCount && !found; ++i) {
        if ((host_properties.memoryTypeBits & (1u << i)) &&
            (memory.memoryTypes[i].propertyFlags & wanted) == wanted) {
            g_memory_type = i;
            found = true;
        }
    }
    if (!found) {
        std::fprintf(stderr, "SOTC PC memory: no coherent host memory type (bits 0x%x), off\n",
                     host_properties.memoryTypeBits);
        return;
    }
    g_chunks.resize((g_size + g_chunk_size - 1) / g_chunk_size);
    // The first chunk now: proves the import works on this driver before anything relies on it.
    const auto start = std::chrono::steady_clock::now();
    if (!Import(g_chunks[0], 0)) {
        g_chunks[0].failed = true;
        std::fprintf(stderr, "SOTC PC memory: import refused by the driver, off\n");
        return;
    }
    g_enabled = true;
    // sotc: SOTC_PC_MEMORY_PREIMPORT=1: every chunk imported now, at boot, on the importer thread:
    // an import while playing stalls the draw thread's own Vulkan calls (the driver locks while
    // it pins the chunk), the first-entry hitch SOTC_TEX_DIRECT was meant to remove.
    if (const char* v = std::getenv("SOTC_PC_MEMORY_PREIMPORT"); v && v[0] == '1') {
        LogWhenAllIn();
        for (u64 i = 1; i < g_chunks.size(); ++i) {
            QueueImport(g_chunks[i], i);
        }
    }
    std::fprintf(stderr,
                 "SOTC PC memory: %llu MiB of game memory, %zu chunks of %u MiB imported on use "
                 "(memory type %u); chunk 0 in %.1f ms\n",
                 static_cast<unsigned long long>(g_size >> 20), g_chunks.size(),
                 static_cast<unsigned>(g_chunk_size >> 20), g_memory_type,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                           start)
                     .count());
}
} // namespace

void Init(const Instance& instance) {
    if (instance.IsExternalMemoryHostEnabled()) {
        g_instance = &instance;
    }
}

bool Ready() {
    if (g_instance && !g_resolved) {
        std::scoped_lock lock{g_mutex};
        if (!g_resolved) {
            Resolve();
        }
    }
    return g_enabled;
}

bool Enabled() {
    return g_enabled;
}

Span Get(const u8* host, u64 size) {
    if (!g_enabled || host < g_base || size == 0) {
        return {};
    }
    const u64 offset = static_cast<u64>(host - g_base);
    if (offset + size > g_size || offset / g_chunk_size != (offset + size - 1) / g_chunk_size) {
        return {};
    }
    const u64 index = offset / g_chunk_size;
    std::scoped_lock lock{g_mutex};
    Chunk& chunk = g_chunks[index];
    if (!chunk.buffer) {
        if (chunk.failed || !Import(chunk, index)) {
            chunk.failed = true;
            return {};
        }
    }
    return {chunk.buffer, offset - index * g_chunk_size};
}

namespace {
std::mutex g_queue_mutex;
std::chrono::steady_clock::time_point g_preimport_start;
std::condition_variable g_queue_cv;
std::deque<u64> g_queue;

void ImporterLoop() {
    for (;;) {
        u64 index;
        {
            std::unique_lock lock{g_queue_mutex};
            g_queue_cv.wait(lock, [] { return !g_queue.empty(); });
            index = g_queue.front();
            g_queue.pop_front();
        }
        // The import itself outside g_mutex: Get keeps answering for the chunks already in.
        Chunk fresh;
        const bool ok = Import(fresh, index);
        std::scoped_lock lock{g_mutex};
        Chunk& chunk = g_chunks[index];
        if (chunk.buffer) { // imported meanwhile by Get (the visibility path imports in place)
            if (ok) {
                g_instance->GetDevice().destroyBuffer(fresh.buffer);
                g_instance->GetDevice().freeMemory(fresh.memory);
            }
            continue;
        }
        if (ok) {
            chunk.memory = fresh.memory;
            chunk.buffer = fresh.buffer;
        } else {
            chunk.failed = true;
        }
        std::unique_lock queue_lock{g_queue_mutex};
        if (g_queue.empty() && g_preimport_start.time_since_epoch().count()) {
            std::fprintf(stderr, "SOTC PC memory: %llu MiB imported in %.1f s\n",
                         static_cast<unsigned long long>(g_imported_bytes.load(std::memory_order_relaxed) >> 20),
                         std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                                       g_preimport_start).count());
            g_preimport_start = {};
        }
    }
}

void LogWhenAllIn() {
    g_preimport_start = std::chrono::steady_clock::now();
}

void QueueImport(Chunk& chunk, u64 index) {
    if (chunk.queued || chunk.failed) {
        return;
    }
    chunk.queued = true;
    static std::once_flag started;
    std::call_once(started, [] { std::thread{ImporterLoop}.detach(); });
    {
        std::scoped_lock lock{g_queue_mutex};
        g_queue.push_back(index);
    }
    g_queue_cv.notify_one();
}
} // namespace

const VideoCore::Buffer* GetBuffer(const u8* host, u64 size, u64* offset, int* why) {
    if (!g_enabled || host < g_base || size == 0) {
        if (why) *why = 1;
        return nullptr;
    }
    const u64 host_offset = static_cast<u64>(host - g_base);
    if (host_offset + size > g_size) {
        if (why) *why = 1;
        return nullptr;
    }
    if (host_offset / g_chunk_size != (host_offset + size - 1) / g_chunk_size) {
        if (why) *why = 2;
        return nullptr;
    }
    const u64 index = host_offset / g_chunk_size;
    std::scoped_lock lock{g_mutex};
    Chunk& chunk = g_chunks[index];
    if (!chunk.buffer) {
        QueueImport(chunk, index);
        if (why) *why = 3;
        return nullptr;
    }
    const Span span{chunk.buffer, host_offset - index * g_chunk_size};
    if (!chunk.wrapper) {
        chunk.wrapper = new VideoCore::Buffer(g_instance->GetDevice(), chunk.buffer,
                                              std::min(g_chunk_size, g_size - index * g_chunk_size));
    }
    *offset = span.offset;
    return chunk.wrapper;
}

bool GetChunk(const u8* host, u64 size, vk::DeviceMemory* memory, u64* byte_offset) {
    if (!g_enabled || host < g_base || size == 0) {
        return false;
    }
    const u64 host_offset = static_cast<u64>(host - g_base);
    if (host_offset + size > g_size ||
        host_offset / g_chunk_size != (host_offset + size - 1) / g_chunk_size) {
        return false; // across a chunk boundary: no single memory holds the range
    }
    const u64 index = host_offset / g_chunk_size;
    std::scoped_lock lock{g_mutex};
    Chunk& chunk = g_chunks[index];
    if (!chunk.memory) {
        QueueImport(chunk, index); // pins the chunk on the importer thread, not on this one
        return false;
    }
    *memory = chunk.memory;
    *byte_offset = host_offset - index * g_chunk_size;
    return true;
}

u64 BytesToChunkEnd(const u8* host) {
    if (!g_enabled || host < g_base) {
        return 0;
    }
    const u64 host_offset = static_cast<u64>(host - g_base);
    if (host_offset >= g_size) {
        return 0;
    }
    return std::min((host_offset / g_chunk_size + 1) * g_chunk_size, g_size) - host_offset;
}

bool ImportExact(const u8* host, u64 size, vk::DeviceMemory* memory) {
    if (!g_enabled || !host || size == 0 || (reinterpret_cast<uintptr_t>(host) & 4095) || (size & 4095)) {
        return false;
    }
    if (host < g_base || static_cast<u64>(host - g_base) + size > g_size) {
        return false;
    }
    const vk::ImportMemoryHostPointerInfoEXT import_info{
        .handleType = vk::ExternalMemoryHandleTypeFlagBits::eHostMappedForeignMemoryEXT,
        .pHostPointer = const_cast<u8*>(host),
    };
    const auto [result, mem] = g_instance->GetDevice().allocateMemory(vk::MemoryAllocateInfo{
        .pNext = &import_info,
        .allocationSize = size,
        .memoryTypeIndex = g_memory_type,
    });
    if (result != vk::Result::eSuccess) {
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1) < 8) {
            std::fprintf(stderr, "SOTC PC memory: exact import of %llu KiB refused (%s)\n",
                         static_cast<unsigned long long>(size >> 10), vk::to_string(result).c_str());
        }
        return false;
    }
    g_imported_bytes.fetch_add(size, std::memory_order_relaxed);
    *memory = mem;
    return true;
}

void FreeExact(vk::DeviceMemory memory, u64 size) {
    if (memory) {
        g_instance->GetDevice().freeMemory(memory);
        g_imported_bytes.fetch_sub(size, std::memory_order_relaxed);
    }
}

u64 ImportedBytes() {
    return g_imported_bytes.load(std::memory_order_relaxed);
}

} // namespace Vulkan::SotcGuestMemory
