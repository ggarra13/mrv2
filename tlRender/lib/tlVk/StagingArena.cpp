// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2025-Present Gonzalo Garramuño
// All rights reserved.

#include <tlVk/StagingArena.h>

#include <FL/vk_enum_string_helper.h>

#include <stdexcept>

namespace tl
{
    namespace vlk
    {
        StagingArena::StagingArena(Fl_Vk_Context& ictx, VkDeviceSize size) :
            ctx(ictx),
            _size(size)
        {
            VkBufferCreateInfo bufInfo = {};
            bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bufInfo.size = size;
            bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

            VmaAllocationCreateInfo allocInfo = {};
            allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            allocInfo.flags =
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;

            // With MAPPED_BIT, VMA maps once and keeps it mapped: take the
            // pointer from the allocation info instead of vmaMapMemory().
            VmaAllocationInfo info = {};
            VK_CHECK(vmaCreateBuffer(ctx.allocator, &bufInfo, &allocInfo,
                                     &_buffer, &_alloc, &info));
            _mapped = static_cast<uint8_t*>(info.pMappedData);
            if (!_mapped)
                throw std::runtime_error("StagingArena: buffer is not mapped");

#ifndef NDEBUG
            vmaSetAllocationName(ctx.allocator, _alloc, "StagingArena");
#endif
        }

        StagingArena::~StagingArena()
        {
            if (_buffer != VK_NULL_HANDLE)
                vmaDestroyBuffer(ctx.allocator, _buffer, _alloc);
        }

        void StagingArena::flush(VkDeviceSize offset, VkDeviceSize size)
        {
            vmaFlushAllocation(ctx.allocator, _alloc, offset, size);
        }
    } // namespace vlk
} // namespace tl
