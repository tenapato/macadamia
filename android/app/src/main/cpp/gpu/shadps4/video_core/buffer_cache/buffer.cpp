// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <numeric>

#include "common/alignment.h"
#include "common/assert.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#include <vk_mem_alloc.h>

namespace VideoCore {

std::string_view BufferTypeName(MemoryType type) {
    switch (type) {
    case MemoryType::HostUncached:
        return "HostUncached";
    case MemoryType::HostCached:
        return "HostCached";
    case MemoryType::Stream:
        return "Stream";
    case MemoryType::DeviceLocal:
        return "DeviceLocal";
    case MemoryType::Sparse:
        return "Sparse";
    case MemoryType::Backed:
        return "Backed";
    case MemoryType::Imported:
        return "Imported";
    default:
        return "Invalid";
    }
}

[[nodiscard]] VkMemoryPropertyFlags MemoryUsagePreferredVmaFlags(MemoryType type) {
    return type != MemoryType::DeviceLocal ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                           : VkMemoryPropertyFlagBits{};
}

[[nodiscard]] VmaAllocationCreateFlags MemoryUsageVmaFlags(MemoryType type) {
    switch (type) {
    case MemoryType::HostUncached:
    case MemoryType::Stream:
        return VMA_ALLOCATION_CREATE_MAPPED_BIT |
               VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    case MemoryType::HostCached:
        return VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
    case MemoryType::DeviceLocal:
    default:
        return {};
    }
}

[[nodiscard]] VmaMemoryUsage MemoryUsageVma(MemoryType type) {
    switch (type) {
    case MemoryType::DeviceLocal:
    case MemoryType::Stream:
        return VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    case MemoryType::HostUncached:
    case MemoryType::HostCached:
        return VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    default:
        return VMA_MEMORY_USAGE_UNKNOWN;
    }
}

UniqueBuffer::UniqueBuffer(vk::Device device_, VmaAllocator allocator_)
    : device{device_}, allocator{allocator_} {}

UniqueBuffer::~UniqueBuffer() {
    Destroy();
}

void UniqueBuffer::Destroy() {
    if (allocation) {
        vmaDestroyBuffer(allocator, buffer, allocation);
    } else if (buffer) {
        device.destroyBuffer(buffer);
    }
    if (memory && owns_memory) {
        device.freeMemory(memory); // MemoryType::Backed: the buffer's own memory goes with it
    }
    buffer = VK_NULL_HANDLE;
    allocation = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
    memory_size = 0;
    bda_addr = 0;
}

void UniqueBuffer::Create(vk::BufferCreateInfo& buffer_ci, MemoryType mem_type,
                          VmaAllocationInfo* out_alloc_info) {
    const bool with_bda = bool(buffer_ci.usage & vk::BufferUsageFlagBits::eShaderDeviceAddress);
    if (mem_type == MemoryType::Backed) {
        // sotc-android (uncharted-android / Bloodborne-Android 075d9e9d0e, GPL-2.0): an arena
        // without sparse binding: a plain buffer bound to one dedicated memory of its full size,
        // device-local first (Adreno memory is unified), else any type the buffer takes.
        buffer = Vulkan::Check(device.createBuffer(buffer_ci));
        const auto reqs = device.getBufferMemoryRequirements(buffer);
        const VkPhysicalDeviceMemoryProperties* props = nullptr;
        vmaGetMemoryProperties(allocator, &props);
        const vk::MemoryAllocateFlagsInfo flags_info = {
            .flags = vk::MemoryAllocateFlagBits::eDeviceAddress,
        };
        vk::Result allocated = vk::Result::eErrorOutOfDeviceMemory;
        for (const bool want_local : {true, false}) {
            for (u32 i = 0; i < props->memoryTypeCount && !memory; ++i) {
                const bool local =
                    props->memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
                if (!((reqs.memoryTypeBits >> i) & 1) || local != want_local) {
                    continue;
                }
                const vk::MemoryAllocateInfo allocate_info = {
                    .pNext = with_bda ? &flags_info : nullptr,
                    .allocationSize = reqs.size,
                    .memoryTypeIndex = i,
                };
                const auto r = device.allocateMemory(allocate_info);
                allocated = r.result;
                if (r.result == vk::Result::eSuccess) {
                    memory = r.value;
                    memory_type = i;
                }
            }
        }
        ASSERT_MSG(memory, "Out of memory for a {} MiB buffer cache arena: {}", reqs.size >> 20,
                   vk::to_string(allocated));
        static bool types_logged = false;  // sotc-android: which memory types the arenas get
        if (!std::exchange(types_logged, true)) {
            for (u32 i = 0; i < props->memoryTypeCount; ++i) {
                std::fprintf(stderr, "SOTC memory type %u: flags %#x heap %u%s%s\n", i,
                             props->memoryTypes[i].propertyFlags, props->memoryTypes[i].heapIndex,
                             (reqs.memoryTypeBits >> i) & 1 ? " (arena ok)" : "",
                             i == memory_type ? " <- arena" : "");
            }
        }
        memory_size = reqs.size;
        Vulkan::Check(device.bindBufferMemory(buffer, memory, 0));
    } else if (mem_type != MemoryType::Sparse) {
        const VmaAllocationCreateFlags bda_flag =
            with_bda ? VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT : 0;
        const VmaAllocationCreateInfo alloc_ci = {
            .flags =
                VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT | bda_flag | MemoryUsageVmaFlags(mem_type),
            .usage = MemoryUsageVma(mem_type),
            .requiredFlags = 0,
            .preferredFlags = MemoryUsagePreferredVmaFlags(mem_type),
            .pool = VK_NULL_HANDLE,
            .pUserData = nullptr,
        };

        const VkBufferCreateInfo buffer_ci_unsafe = static_cast<VkBufferCreateInfo>(buffer_ci);
        VkBuffer unsafe_buffer{};
        VkResult result = vmaCreateBuffer(allocator, &buffer_ci_unsafe, &alloc_ci, &unsafe_buffer,
                                          &allocation, out_alloc_info);
        VmaAllocationCreateInfo over_budget_ci = alloc_ci;
        over_budget_ci.flags &= ~VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
        if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            // Same as images: going over the video memory budget beats aborting.
            result = vmaCreateBuffer(allocator, &buffer_ci_unsafe, &over_budget_ci,
                                     &unsafe_buffer, &allocation, out_alloc_info);
        }
        if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            // sotc: the video heap is really full (imported game memory pins it: exit 23 was a
            // GPU assert here). System RAM is slower GPU access but beats aborting, the same
            // fallback the arena path has in buffer_cache.cpp.
            static bool warned = false;
            if (!warned) {
                warned = true;
                LOG_WARNING(Render, "Video memory exhausted, allocating a buffer in system RAM");
            }
            VmaAllocationCreateInfo host_ci = over_budget_ci;
            host_ci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            result = vmaCreateBuffer(allocator, &buffer_ci_unsafe, &host_ci, &unsafe_buffer,
                                     &allocation, out_alloc_info);
        }
        if (result != VK_SUCCESS) {
            const VkPhysicalDeviceMemoryProperties* props{};
            vmaGetMemoryProperties(allocator, &props);
            std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
            vmaGetHeapBudgets(allocator, budgets.data());
            for (u32 heap = 0; heap < props->memoryHeapCount; ++heap) {
                LOG_CRITICAL(Render, "Heap {} ({}): usage {} MB, budget {} MB, ours {} MB", heap,
                             props->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT
                                 ? "video"
                                 : "system",
                             budgets[heap].usage >> 20, budgets[heap].budget >> 20,
                             budgets[heap].statistics.blockBytes >> 20);
            }
        }
        ASSERT_MSG(result == VK_SUCCESS, "Failed allocating {} buffer of {} KB with error {}",
                   BufferTypeName(mem_type), buffer_ci.size >> 10,
                   vk::to_string(vk::Result{result}));
        buffer = vk::Buffer{unsafe_buffer};
    } else {
        buffer_ci.flags |=
            vk::BufferCreateFlagBits::eSparseBinding | vk::BufferCreateFlagBits::eSparseResidency;
        buffer = Vulkan::Check(device.createBuffer(buffer_ci));
    }

    if (with_bda) {
        const vk::BufferDeviceAddressInfo bda_info = {
            .buffer = buffer,
        };
        auto bda_result = device.getBufferAddress(bda_info);
        ASSERT_MSG(bda_result != 0, "Failed to get buffer device address");
        bda_addr = bda_result;
    }
}

bool UniqueBuffer::CreateImported(vk::BufferCreateInfo& buffer_ci, vk::DeviceMemory external,
                                  u64 external_offset) {
    // sotc: the buffer cache's arena backed by an imported chunk of the game's own memory
    // (SotcGuestMemory, SOTC_PC_MEMORY): a plain buffer bound into that memory at
    // external_offset. Its device address is the chunk's GPU address plus the offset, so the
    // BDA page table and the copies of the cache need no change. The memory stays the chunk's.
    const bool with_bda = bool(buffer_ci.usage & vk::BufferUsageFlagBits::eShaderDeviceAddress);
    const vk::ExternalMemoryBufferCreateInfo external_ci{
        .handleTypes = vk::ExternalMemoryHandleTypeFlagBits::eHostMappedForeignMemoryEXT,
    };
    buffer_ci.pNext = &external_ci;
    const auto [result, buf] = device.createBuffer(buffer_ci);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    buffer = buf;
    const auto reqs = device.getBufferMemoryRequirements(buffer);
    if (external_offset % reqs.alignment != 0 ||
        device.bindBufferMemory(buffer, external, external_offset) != vk::Result::eSuccess) {
        device.destroyBuffer(buffer);
        buffer = VK_NULL_HANDLE;
        return false;
    }
    memory = external;
    owns_memory = false;
    if (with_bda) {
        const vk::DeviceAddress addr =
            device.getBufferAddress(vk::BufferDeviceAddressInfo{.buffer = buffer});
        if (addr == 0) { // no device address on the imported memory: not usable as an arena
            device.destroyBuffer(buffer);
            buffer = VK_NULL_HANDLE;
            memory = VK_NULL_HANDLE;
            return false;
        }
        bda_addr = addr;
    }
    return true;
}

Buffer::Buffer(const Vulkan::Instance& instance, VAddr cpu_addr_, u64 size_bytes_,
               vk::DeviceMemory external_memory, u64 external_offset)
    : cpu_addr{cpu_addr_}, size_bytes{size_bytes_}, mem_type{MemoryType::Imported},
      buffer{instance.GetDevice(), instance.GetAllocator()} {
    vk::BufferCreateInfo buffer_ci = {
        .size = size_bytes,
        .usage = AllFlags,
        .sharingMode = vk::SharingMode::eExclusive,
    };
    buffer.CreateImported(buffer_ci, external_memory, external_offset);
    // The imported game memory is host-coherent (KGSL_MEMFLAGS_IOCOHERENT): what either side
    // writes is what the other reads, with no flush.
    is_coherent = true;
    if (Handle()) {
        Vulkan::SetObjectName(instance.GetDevice(), Handle(), "Buffer {:#x}:{:#x} (imported)",
                              cpu_addr, size_bytes);
    }
}

Buffer::Buffer(const Vulkan::Instance& instance, VAddr cpu_addr_, u64 size_bytes_,
               MemoryType mem_type_, std::string_view debug_name)
    : cpu_addr{cpu_addr_}, size_bytes{size_bytes_}, mem_type{mem_type_},
      buffer{instance.GetDevice(), instance.GetAllocator()} {

    vk::BufferCreateInfo buffer_ci = {
        .size = size_bytes,
        .usage = AllFlags,
        .sharingMode = vk::SharingMode::eExclusive,
    };
    VmaAllocationInfo alloc_info{};
    buffer.Create(buffer_ci, mem_type, &alloc_info);

    const auto device = instance.GetDevice();
    if (!debug_name.empty()) {
        Vulkan::SetObjectName(device, Handle(), debug_name);
    } else {
        Vulkan::SetObjectName(device, Handle(), "Buffer {:#x}:{:#x}", cpu_addr, size_bytes);
    }

    if (mem_type != MemoryType::Sparse && mem_type != MemoryType::Backed) {
        VkMemoryPropertyFlags property_flags{};
        vmaGetAllocationMemoryProperties(instance.GetAllocator(), buffer.allocation,
                                         &property_flags);
        if (alloc_info.pMappedData) {
            mapped_data = std::span<u8>{std::bit_cast<u8*>(alloc_info.pMappedData), size_bytes};
        }
        is_coherent = property_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    } else if (mem_type == MemoryType::Backed) {
        // sotc-android: SOTC_RB_DIRECT (on): an arena whose memory the CPU can see (unified
        // memory on the Adreno: Turnip's first device-local type is host-visible and coherent)
        // stays mapped, so a readback of data the GPU already finished is a plain copy
        // (BufferCache::BeginAsyncReadback) instead of a copy on the second queue and its wait.
        static const bool direct = [] {
            const char* v = std::getenv("SOTC_RB_DIRECT");
            return !v || v[0] != '0';
        }();
        const VkPhysicalDeviceMemoryProperties* props = nullptr;
        vmaGetMemoryProperties(instance.GetAllocator(), &props);
        const VkMemoryPropertyFlags flags = props->memoryTypes[buffer.memory_type].propertyFlags;
        if (direct && (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
            const auto [result, ptr] = device.mapMemory(buffer.memory, 0, VK_WHOLE_SIZE);
            if (result == vk::Result::eSuccess && ptr) {
                mapped_data = std::span<u8>{static_cast<u8*>(ptr), size_bytes};
                is_coherent = flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            }
        }
    }
}

void Buffer::Flush(u64 offset, u64 size) {
    if (mapped_data.empty() || is_coherent) {
        return;
    }
    vmaFlushAllocation(buffer.allocator, buffer.allocation, offset, size);
}

void Buffer::Invalidate(u64 offset, u64 size) {
    if (mapped_data.empty() || is_coherent) {
        return;
    }
    vmaInvalidateAllocation(buffer.allocator, buffer.allocation, offset, size);
}

constexpr u64 WATCHES_INITIAL_RESERVE = 0x100;
constexpr u64 WATCHES_RESERVE_CHUNK = 0x100;

StreamBuffer::StreamBuffer(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler_,
                           MemoryType mem_type, u64 size_bytes)
    : Buffer{instance, 0, size_bytes, mem_type}, scheduler{scheduler_},
      non_coherent_atom_size{instance.NonCoherentAtomSize()} {
    ReserveWatches(current_watches, WATCHES_INITIAL_RESERVE);
    ReserveWatches(previous_watches, WATCHES_INITIAL_RESERVE);
    Vulkan::SetObjectName(instance.GetDevice(), Handle(), "StreamBuffer({}):{:#x}",
                          BufferTypeName(mem_type), size_bytes);
}

bool StreamBuffer::PrepareMap(u64 size, u64 alignment, bool allow_wait) {
    if (!mapped_data.empty() && !is_coherent) {
        size = Common::AlignUp(size, non_coherent_atom_size);
        alignment =
            alignment > 0 ? std::lcm(alignment, non_coherent_atom_size) : non_coherent_atom_size;
    }

    if (size > this->size_bytes) {
        return false;
    }

    if (alignment > 0) {
        offset = Common::AlignUp(offset, alignment);
    }

    if (offset + size > this->size_bytes) {
        // The buffer would overflow, save the amount of used watches and reset the state.
        invalidation_mark = current_watch_cursor;
        current_watch_cursor = 0;
        offset = 0;
        ++wrap_generation;

        // Swap watches and reset waiting cursors.
        std::swap(previous_watches, current_watches);
        wait_cursor = 0;
        wait_bound = 0;
    }

    if (!WaitPendingOperations(offset + size, allow_wait)) {
        return false;
    }

    mapped_size = size;
    return true;
}

std::pair<u8*, u64> StreamBuffer::Map(u64 size, u64 alignment, bool allow_wait) {
    if (!PrepareMap(size, alignment, allow_wait)) {
        return {nullptr, 0};
    }
    u8* const data = mapped_data.empty() ? nullptr : mapped_data.data() + offset;
    return {data, offset};
}

void StreamBuffer::Commit() {
    if (mem_type == MemoryType::HostCached) {
        Invalidate(offset, mapped_size);
    } else {
        Flush(offset, mapped_size);
    }
    AdvanceAndWatch();
}

std::optional<u64> StreamBuffer::Reserve(u64 size, u64 alignment, bool allow_wait) {
    if (!PrepareMap(size, alignment, allow_wait)) {
        return std::nullopt;
    }
    const u64 reserved_offset = offset;
    AdvanceAndWatch();
    return reserved_offset;
}

void StreamBuffer::AdvanceAndWatch() {
    offset += mapped_size;
    const u64 tick = scheduler.CurrentTick();
    last_tick = tick;

    // Extend the last watch if it belongs to the same tick.
    if (current_watch_cursor != 0 && current_watches[current_watch_cursor - 1].tick == tick) {
        current_watches[current_watch_cursor - 1].upper_bound = offset;
        return;
    }

    if (current_watch_cursor + 1 >= current_watches.size()) {
        // Ensure that there are enough watches.
        ReserveWatches(current_watches, WATCHES_RESERVE_CHUNK);
    }

    auto& watch = current_watches[current_watch_cursor++];
    watch.upper_bound = offset;
    watch.tick = tick;
}

void StreamBuffer::ReserveWatches(std::vector<Watch>& watches, std::size_t grow_size) {
    watches.resize(watches.size() + grow_size);
}

bool StreamBuffer::WaitPendingOperations(u64 requested_upper_bound, bool allow_wait) {
    if (!invalidation_mark) {
        return true;
    }
    while (requested_upper_bound > wait_bound && wait_cursor < *invalidation_mark) {
        auto& watch = previous_watches[wait_cursor];
        if (!scheduler.IsFree(watch.tick) && !allow_wait) {
            return false;
        }
        scheduler.Wait(watch.tick);
        wait_bound = watch.upper_bound;
        ++wait_cursor;
    }
    return true;
}

} // namespace VideoCore
