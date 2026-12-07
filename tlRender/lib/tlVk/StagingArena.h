// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2025-Present Gonzalo Garramuño
// All rights reserved.

#pragma once

#include <tlVk/Vk.h>

#include <cstdint>

namespace tl
{
    namespace vlk
    {
        //! Host-visible, persistently mapped, bump-allocated upload buffer.
        //!
        //! One arena is owned per frame in flight.  Call reset() once at the
        //! start of a frame, after that frame's fence has been waited on.
        //! Not thread safe: use from the render thread only.
        class StagingArena
        {
        public:
            StagingArena(Fl_Vk_Context& ctx, VkDeviceSize size);
            ~StagingArena();

            StagingArena(const StagingArena&) = delete;
            StagingArena& operator=(const StagingArena&) = delete;

            void reset()
            {
                _offset = 0;
            }

            //! Reserve size bytes.  Returns false if the arena is full.
            bool alloc(VkDeviceSize size, uint8_t*& ptr, VkDeviceSize& offset)
            {
                // 256 satisfies bufferOffset alignment (multiple of 4 and of
                // the texel size) for every format we upload.
                constexpr VkDeviceSize align = 256;
                const VkDeviceSize o = (_offset + align - 1) & ~(align - 1);
                if (o > _size || size > _size - o)
                    return false;
                ptr = _mapped + o;
                offset = o;
                _offset = o + size;
                if (_offset > _highWater)
                    _highWater = _offset;
                return true;
            }

            //! Make CPU writes visible to the GPU.  A no-op on coherent
            //! memory, required on non-coherent memory.
            void flush(VkDeviceSize offset, VkDeviceSize size);

            VkBuffer buffer() const { return _buffer; }
            VkDeviceSize capacity() const { return _size; }
            VkDeviceSize used() const { return _offset; }
            VkDeviceSize highWater() const { return _highWater; }

        private:
            Fl_Vk_Context& ctx;
            VkBuffer _buffer = VK_NULL_HANDLE;
            VmaAllocation _alloc = VK_NULL_HANDLE;
            uint8_t* _mapped = nullptr;
            VkDeviceSize _size = 0;
            VkDeviceSize _offset = 0;
            VkDeviceSize _highWater = 0;
        };
    } // namespace vlk
} // namespace tl
