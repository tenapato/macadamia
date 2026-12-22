#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""SotC-Android local Turnip patch: VK_EXT_external_memory_host via KGSL user-address import.

Run from the Mesa source root, after StevenMXZ/Adreno-Tools-Drivers' own patches. Every edit is
anchored on exact source text and fails if Mesa changed there. Not submitted upstream.
"""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def edit(path: str, old: str, new: str, what: str) -> None:
    p = Path(path)
    text = p.read_text()
    if new in text:
        return  # already applied
    count = text.count(old)
    if count != 1:
        sys.exit(f"sotc_guest_import: {what}: anchor found {count} times in {path}")
    p.write_text(text.replace(old, new, 1))


# 1) tu_knl.h: add bo_init_useraddr to vtable (after bo_init_dmabuf)
edit("src/freedreno/vulkan/tu_knl.h",
     "   VkResult (*bo_init_dmabuf)(struct tu_device *dev, struct tu_bo **out_bo,\n"
     "                              uint64_t size, uint64_t align,\n"
     "                              enum tu_bo_alloc_flags flags, int prime_fd);",
     "   VkResult (*bo_init_dmabuf)(struct tu_device *dev, struct tu_bo **out_bo,\n"
     "                              uint64_t size, uint64_t align,\n"
     "                              enum tu_bo_alloc_flags flags, int prime_fd);\n"
     "   VkResult (*bo_init_useraddr)(struct tu_device *dev, struct tu_bo **out_bo,\n"
     "                                uint64_t size, uint64_t align,\n"
     "                                enum tu_bo_alloc_flags flags, void *host_ptr);",
     "vtable entry")

# 2) tu_knl.h: declare tu_bo_init_useraddr wrapper (after tu_bo_init_dmabuf decl)
edit("src/freedreno/vulkan/tu_knl.h",
     "VkResult\ntu_bo_init_dmabuf(struct tu_device *dev,\n"
     "                  struct tu_bo **bo,\n"
     "                  uint64_t size,\n"
     "                  uint64_t align,\n"
     "                  enum tu_bo_alloc_flags flags,\n"
     "                  int fd);",
     "VkResult\ntu_bo_init_dmabuf(struct tu_device *dev,\n"
     "                  struct tu_bo **bo,\n"
     "                  uint64_t size,\n"
     "                  uint64_t align,\n"
     "                  enum tu_bo_alloc_flags flags,\n"
     "                  int fd);\n\nVkResult\ntu_bo_init_useraddr(struct tu_device *dev,\n"
     "                  struct tu_bo **bo,\n"
     "                  uint64_t size,\n"
     "                  uint64_t align,\n"
     "                  enum tu_bo_alloc_flags flags,\n"
     "                  void *host_ptr);",
     "wrapper declaration")

# 3) tu_knl.cc: implement tu_bo_init_useraddr wrapper (after tu_bo_init_dmabuf impl)
edit("src/freedreno/vulkan/tu_knl.cc",
     "   if (!(*bo)->unique_id)\n"
     "      (*bo)->unique_id = (*bo)->gem_handle;\n\n"
     "   return VK_SUCCESS;\n"
     "}\n\n"
     "int\ntu_bo_export_dmabuf(struct tu_device *dev, struct tu_bo *bo)",
     "   if (!(*bo)->unique_id)\n"
     "      (*bo)->unique_id = (*bo)->gem_handle;\n\n"
     "   return VK_SUCCESS;\n"
     "}\n\nVkResult\ntu_bo_init_useraddr(struct tu_device *dev,\n"
     "                  struct tu_bo **bo,\n"
     "                  uint64_t size,\n"
     "                  uint64_t align,\n"
     "                  enum tu_bo_alloc_flags flags,\n"
     "                  void *host_ptr)\n"
     "{\n"
     "   assert(!(flags & ~TU_BO_ALLOC_REPLAYABLE));\n"
     "   size = align64(size, os_page_size);\n"
     "   VkResult result = dev->instance->knl->bo_init_useraddr(dev, bo, size, align, flags, host_ptr);\n"
     "   if (result != VK_SUCCESS)\n"
     "      return result;\n\n"
     "   if (dev->physical_device->has_cached_non_coherent_memory)\n"
     "      (*bo)->cached_non_coherent = true;\n\n"
     "   return VK_SUCCESS;\n"
     "}\n\n"
     "int\ntu_bo_export_dmabuf(struct tu_device *dev, struct tu_bo *bo)",
     "wrapper implementation")

# 4) tu_knl_kgsl.cc: add kgsl_bo_init_useraddr BEFORE kgsl_knl_funcs
# Anchor on the unique function header line
edit("src/freedreno/vulkan/tu_knl_kgsl.cc",
     "static const struct tu_knl kgsl_knl_funcs = {",
     "static VkResult\nkgsl_bo_init_useraddr(struct tu_device *dev,\n"
     "                    struct tu_bo **out_bo,\n"
     "                    uint64_t size,\n"
     "                    uint64_t align,\n"
     "                    enum tu_bo_alloc_flags flags,\n"
     "                    void *host_ptr)\n"
     "{\n"
     "   struct kgsl_gpuobj_import_useraddr import_useraddr = {\n"
     "      .virtaddr = reinterpret_cast<uint64_t>(host_ptr),\n"
     "   };\n"
     "   struct kgsl_gpuobj_import req = {\n"
     "      .priv = reinterpret_cast<uintptr_t>(&import_useraddr),\n"
     "      .priv_len = size,\n"
     "      .flags = (KGSL_CACHEMODE_WRITEBACK << KGSL_CACHEMODE_SHIFT) |\n"
     "               KGSL_MEMFLAGS_IOCOHERENT,\n"
     "      .type = KGSL_USER_MEM_TYPE_ADDR,\n"
     "   };\n"
     "   int ret;\n\n"
     "   req.flags |= kgsl_align_flag(align);\n\n"
     "   ret = safe_ioctl(dev->physical_device->local_fd,\n"
     "                    IOCTL_KGSL_GPUOBJ_IMPORT, &req);\n"
     "   if (ret)\n"
     "      return vk_errorf(dev, VK_ERROR_OUT_OF_DEVICE_MEMORY,\n"
     "                       \"Failed to import user address (%s)\\n\", strerror(errno));\n\n"
     "   struct kgsl_gpuobj_info info_req = {\n"
     "      .id = req.id,\n"
     "   };\n\n"
     "   ret = safe_ioctl(dev->physical_device->local_fd,\n"
     "                    IOCTL_KGSL_GPUOBJ_INFO, &info_req);\n"
     "   if (ret) {\n"
     "      struct kgsl_gpumem_free_id free_req = {\n"
     "         .id = req.id,\n"
     "      };\n"
     "      safe_ioctl(dev->physical_device->local_fd, IOCTL_KGSL_GPUMEM_FREE_ID,\n"
     "                 &free_req);\n\n"
     "      return vk_errorf(dev, VK_ERROR_OUT_OF_DEVICE_MEMORY,\n"
     "                       \"Failed to get user address info (%s)\\n\", strerror(errno));\n"
     "   }\n\n"
     "   struct tu_bo* bo = tu_device_lookup_bo(dev, req.id);\n"
     "   assert(bo && bo->gem_handle == 0);\n\n"
     "   *bo = (struct tu_bo) {\n"
     "      .gem_handle = req.id,\n"
     "      .size = info_req.size,\n"
     "      .iova = info_req.gpuaddr,\n"
     "      .name = tu_debug_bos_add(dev, info_req.size, \"useraddr\"),\n"
     "      .refcnt = 1,\n"
     "      .shared_fd = -1,\n"
     "   };\n\n"
     "   bo->unique_id = 0;\n\n"
     "   tu_dump_bo_init(dev, bo);\n\n"
     "   *out_bo = bo;\n\n"
     "   return VK_SUCCESS;\n"
     "}\n\nstatic const struct tu_knl kgsl_knl_funcs = {",
     "kgsl implementation")

# 5) tu_knl_kgsl.cc: register bo_init_useraddr in kgsl_knl_funcs (after bo_init_dmabuf)
edit("src/freedreno/vulkan/tu_knl_kgsl.cc",
     "      .bo_init_dmabuf = kgsl_bo_init_dmabuf,\n"
     "      .bo_export_dmabuf = kgsl_bo_export_dmabuf,",
     "      .bo_init_dmabuf = kgsl_bo_init_dmabuf,\n"
     "      .bo_init_useraddr = kgsl_bo_init_useraddr,\n"
     "      .bo_export_dmabuf = kgsl_bo_export_dmabuf,",
     "knl registration")

# 6) tu_device.cc: advertise EXT_external_memory_host
edit("src/freedreno/vulkan/tu_device.cc",
     "      .EXT_external_memory_dma_buf = true,\n",
     "      .EXT_external_memory_host = true,\n"
     "      .EXT_external_memory_dma_buf = true,\n",
     "extension advertisement")

# 7) tu_device.cc: implement tu_GetMemoryHostPointerPropertiesEXT (after tu_GetMemoryFdPropertiesKHR)
edit("src/freedreno/vulkan/tu_device.cc",
     "VKAPI_ATTR VkResult VKAPI_CALL\ntu_GetMemoryFdPropertiesKHR(VkDevice _device,\n"
     "                            VkExternalMemoryHandleTypeFlagBits handleType,\n"
     "                            int fd,\n"
     "                            VkMemoryFdPropertiesKHR *pMemoryFdProperties)\n"
     "{\n"
     "   VK_FROM_HANDLE(tu_device, device, _device);\n"
     "   assert(handleType == VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT);\n"
     "   pMemoryFdProperties->memoryTypeBits =\n"
     "      (1 << device->physical_device->memory.non_lazy_type_count) - 1;\n"
     "   return VK_SUCCESS;\n"
     "}\n",
     "VKAPI_ATTR VkResult VKAPI_CALL\ntu_GetMemoryFdPropertiesKHR(VkDevice _device,\n"
     "                            VkExternalMemoryHandleTypeFlagBits handleType,\n"
     "                            int fd,\n"
     "                            VkMemoryFdPropertiesKHR *pMemoryFdProperties)\n"
     "{\n"
     "   VK_FROM_HANDLE(tu_device, device, _device);\n"
     "   assert(handleType == VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT);\n"
     "   pMemoryFdProperties->memoryTypeBits =\n"
     "      (1 << device->physical_device->memory.non_lazy_type_count) - 1;\n"
     "   return VK_SUCCESS;\n"
     "}\n\nVKAPI_ATTR VkResult VKAPI_CALL\ntu_GetMemoryHostPointerPropertiesEXT(VkDevice _device,\n"
     "                                 VkExternalMemoryHandleTypeFlagBits handleType,\n"
     "                                 const void *pHostPointer,\n"
     "                                 VkMemoryHostPointerPropertiesEXT *pMemoryHostPointerProperties)\n"
     "{\n"
     "   VK_FROM_HANDLE(tu_device, device, _device);\n\n"
     "   if (handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT &&\n"
     "       handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_MAPPED_FOREIGN_MEMORY_BIT_EXT) {\n"
     "      return VK_ERROR_INVALID_EXTERNAL_HANDLE;\n"
     "   }\n\n"
     "   pMemoryHostPointerProperties->memoryTypeBits =\n"
     "      (1 << device->physical_device->memory.non_lazy_type_count) - 1;\n"
     "   return VK_SUCCESS;\n"
     "}\n",
     "GetMemoryHostPointerPropertiesEXT")

# 8) tu_device.cc: add host pointer import branch in tu_AllocateMemory
# Anchor on the fd_info find
edit("src/freedreno/vulkan/tu_device.cc",
     "   const VkImportMemoryFdInfoKHR *fd_info =\n"
     "      vk_find_struct_const(pAllocateInfo->pNext, IMPORT_MEMORY_FD_INFO_KHR);\n\n"
     "   const VkBufferDeviceAddressAlignmentAllocateInfoVALVE *align_info =\n"
     "      vk_find_struct_const(pAllocateInfo->pNext,\n"
     "                           BUFFER_DEVICE_ADDRESS_ALIGNMENT_ALLOCATE_INFO_VALVE);",
     "   const VkImportMemoryFdInfoKHR *fd_info =\n"
     "      vk_find_struct_const(pAllocateInfo->pNext, IMPORT_MEMORY_FD_INFO_KHR);\n\n"
     "   const VkImportMemoryHostPointerInfoEXT *host_ptr_info =\n"
     "      vk_find_struct_const(pAllocateInfo->pNext, IMPORT_MEMORY_HOST_POINTER_INFO_EXT);\n\n"
     "   const VkBufferDeviceAddressAlignmentAllocateInfoVALVE *align_info =\n"
     "      vk_find_struct_const(pAllocateInfo->pNext,\n"
     "                           BUFFER_DEVICE_ADDRESS_ALIGNMENT_ALLOCATE_INFO_VALVE);",
     "host pointer info find")

# 9) tu_device.cc: add the host pointer import branch (after ahb case)
edit("src/freedreno/vulkan/tu_device.cc",
     "   } else if (mem->vk.ahardware_buffer) {\n"
     "#ifdef VK_USE_PLATFORM_ANDROID_KHR\n"
     "      const native_handle_t *handle = AHardwareBuffer_getNativeHandle(mem->vk.ahardware_buffer);\n"
     "      assert(handle->numFds > 0);\n"
     "      size_t size = lseek(handle->data[0], 0, SEEK_END);\n"
     "      result = tu_bo_init_dmabuf(device, &mem->bo, size, alignment, alloc_flags,\n"
     "                                 handle->data[0]);\n"
     "#else\n"
     "      result = VK_ERROR_FEATURE_NOT_PRESENT;\n"
     "#endif\n"
     "   } else {",
     "   } else if (mem->vk.ahardware_buffer) {\n"
     "#ifdef VK_USE_PLATFORM_ANDROID_KHR\n"
     "      const native_handle_t *handle = AHardwareBuffer_getNativeHandle(mem->vk.ahardware_buffer);\n"
     "      assert(handle->numFds > 0);\n"
     "      size_t size = lseek(handle->data[0], 0, SEEK_END);\n"
     "      result = tu_bo_init_dmabuf(device, &mem->bo, size, alignment, alloc_flags,\n"
     "                                 handle->data[0]);\n"
     "#else\n"
     "      result = VK_ERROR_FEATURE_NOT_PRESENT;\n"
     "#endif\n"
     "   } else if (host_ptr_info && host_ptr_info->handleType) {\n"
     "      assert(host_ptr_info->handleType ==\n"
     "                VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT ||\n"
     "             host_ptr_info->handleType ==\n"
     "                VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_MAPPED_FOREIGN_MEMORY_BIT_EXT);\n\n"
     "      result = tu_bo_init_useraddr(device, &mem->bo, pAllocateInfo->allocationSize,\n"
     "                                   alignment, alloc_flags,\n"
     "                                   const_cast<void *>(host_ptr_info->pHostPointer));\n"
     "   } else {",
     "host pointer import branch")

print("sotc_guest_import: VK_EXT_external_memory_host + KGSL user-address import applied")