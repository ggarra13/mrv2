// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// Copyright (c) 2025-Present Gonzalo Garramuño
// All rights reserved.

#include <tlVk/StagingArena.h>
#include <tlVk/Texture.h>
#include <tlVk/Vk.h>

#include <tlCore/Assert.h>
#include <tlCore/Error.h>
#include <tlCore/String.h>
#include <tlCore/Util.h>

#include <FL/Fl_Vk_Utils.H>
#include <FL/vk_enum_string_helper.h>

#include <array>
#include <iostream>
#include <string>
#include <vector>

#include <atomic>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <cstdint>
#include <cstddef>


namespace tl
{
    namespace vlk
    {
        TLRENDER_ENUM_IMPL(
            TextureBorder,
            "ClampToEdge",
            "Repeat",
            "MirroredRepeat",
            "ClampToBorder",
            "MirrorClampToEdge",
            );
        TLRENDER_ENUM_SERIALIZE_IMPL(TextureBorder);

        VkSamplerAddressMode getTextureBorder(TextureBorder value)
        {
            VkSamplerAddressMode out = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            switch (value)
            {
            case TextureBorder::ClampToEdge:
                out = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                break;
            case TextureBorder::Repeat:
                out = VK_SAMPLER_ADDRESS_MODE_REPEAT;
                break;
            case TextureBorder::MirroredRepeat:
                out = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
                break;
            case TextureBorder::ClampToBorder:
                out = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
                break;
            case TextureBorder::MirrorClampToEdge:
                out = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
                break;
            default:
                std::cerr << "Unhandled texture sampler border " << (int) value << std::endl;
                break;
            };
            return out;
        }

        std::size_t getDataByteCount(
            const VkImageType type, uint32_t w, uint32_t h, uint32_t d,
            VkFormat format)
        {
            std::size_t out = 0;
            switch (type)
            {
            case VK_IMAGE_TYPE_1D:
                h = d = 1;
                break;
            case VK_IMAGE_TYPE_2D:
                d = 1;
                break;
            default:
                break;
            }

            switch (format)
            {
            case VK_FORMAT_R8_UNORM:
                out = w * h * d * sizeof(uint8_t);   // L_U8
                break;
            case VK_FORMAT_R16_UNORM:
                out = w * h * d * sizeof(uint16_t);   // L_U16
                break;
            case VK_FORMAT_R32_UINT:
                out = w * h * d * sizeof(uint32_t);   // L_U32
                break;
            case VK_FORMAT_R16_SFLOAT:
                out = w * h * d * sizeof(uint16_t);   // L_F16
                break;
            case VK_FORMAT_R32_SFLOAT:
                out = w * h * d * sizeof(float);      // L_F32
                break;

            case VK_FORMAT_R8G8_UNORM:
                out = 2 * w * h * d * sizeof(uint8_t);  // LA_U8
                break;
            case VK_FORMAT_R16G16_UNORM:
                out = 2 * w * h * d * sizeof(uint16_t); // LA_U16
                break;
            case VK_FORMAT_R32G32_UINT:
                out = 2 * w * h * d * sizeof(uint32_t);  // LA_U32
                break;
            case VK_FORMAT_R16G16_SFLOAT:
                out = 2 * w * h * d * sizeof(uint16_t);  // LA_F16
                break;
            case VK_FORMAT_R32G32_SFLOAT:
                out = 2 * w * h * d * sizeof(float);     // LA_F32
                break;

            case VK_FORMAT_R8G8B8_UNORM:
                out = 3 * w * h * d * sizeof(uint8_t);      // RGB_U8
                break;
            case VK_FORMAT_R16G16B16_UNORM:
                out = 3 * w * h * d * sizeof(uint16_t);    // RGB_U16
                break;
            case VK_FORMAT_R32G32B32_UINT:
                out = 3 * w * h * d * sizeof(uint32_t);    // RGB_U32
                break;
            case VK_FORMAT_R16G16B16_SFLOAT:
                out = 3 * w * h * d * sizeof(uint16_t);   // RGB_F16
                break;
            case VK_FORMAT_R32G32B32_SFLOAT:
                out = 3 * w * h * d * sizeof(float);   // RGB_F32
                break;

            case VK_FORMAT_A2R10G10B10_UINT_PACK32:      // RGB_U10
            case VK_FORMAT_A2R10G10B10_UNORM_PACK32:     // RGB_U32
                out = w * h * d * sizeof(uint32_t);
                break;

            case VK_FORMAT_R8G8B8A8_UNORM:
                out = 4 * w * h * d * sizeof(uint8_t);  // RGBA_U8
                break;
            case VK_FORMAT_R16G16B16A16_UNORM:
                out = 4 * w * h * d * sizeof(uint16_t);  // RGBA_U16
                break;
            case VK_FORMAT_R32G32B32A32_UINT:
                out = 4 * w * h * d * sizeof(uint32_t);  // RGBA_U32
                break;
            case VK_FORMAT_R16G16B16A16_SFLOAT:
                out = 4 * w * h * d * sizeof(uint16_t);  // RGBA_F16
                break;
            case VK_FORMAT_R32G32B32A32_SFLOAT:
                out = 4 * w * h * d * sizeof(float);  // RGBA_F32
                break;

            default:
                break;
            }
            return out;
        }

        VkFormat getTextureFormat(image::PixelType type)
        {
            const std::array<
                VkFormat, static_cast<std::size_t>(image::PixelType::Count)>
                data = {
                    VK_FORMAT_UNDEFINED,

                    VK_FORMAT_R8_UNORM,   // L_U8
                    VK_FORMAT_R16_UNORM,  // L_U16
                    VK_FORMAT_R32_UINT,   // L_U32
                    VK_FORMAT_R16_SFLOAT, // L_F16
                    VK_FORMAT_R32_SFLOAT, // L_F32

                    VK_FORMAT_R8G8_UNORM,    // LA_U8
                    VK_FORMAT_R16G16_UNORM,  // LA_U16
                    VK_FORMAT_R32G32_UINT,   // LA_U32
                    VK_FORMAT_R16G16_SFLOAT, // LA_F16
                    VK_FORMAT_R32G32_SFLOAT, // LA_F32

                    VK_FORMAT_R8G8B8_UNORM,  // RGB_U8
                    //VK_FORMAT_R32G32B32A32_SFLOAT,
                    VK_FORMAT_A2R10G10B10_UNORM_PACK32, // RGB_U10
                    VK_FORMAT_R16G16B16_UNORM,  // RGB_U16
                    VK_FORMAT_R32G32B32_UINT,   // RGB_U32
                    VK_FORMAT_R16G16B16_SFLOAT, // RGB_F16
                    VK_FORMAT_R32G32B32_SFLOAT, // RGB_F32

                    VK_FORMAT_R8G8B8A8_UNORM,     // RGBA_U8
                    VK_FORMAT_R16G16B16A16_UNORM, // RGBA_U16
                    VK_FORMAT_R32G32B32A32_UINT,  // RGBA_U32
                    VK_FORMAT_R16G16B16A16_SFLOAT, // RGBA_F16
                    VK_FORMAT_R32G32B32A32_SFLOAT, // RGBA_F32


                    VK_FORMAT_UNDEFINED, // YUV_420P_U8
                    VK_FORMAT_UNDEFINED, // YUV_422P_U8
                    VK_FORMAT_UNDEFINED, // YUV_444P_U8

                    VK_FORMAT_UNDEFINED, // YUV_420P_U10
                    VK_FORMAT_UNDEFINED, // YUV_422P_U10
                    VK_FORMAT_UNDEFINED, // YUV_444P_U10

                    VK_FORMAT_UNDEFINED, // YUV_420P_U12
                    VK_FORMAT_UNDEFINED, // YUV_422P_U12
                    VK_FORMAT_UNDEFINED, // YUV_444P_U12

                    // YUV_*P_U16
                    VK_FORMAT_UNDEFINED, // YUV_420P_U16
                    VK_FORMAT_UNDEFINED, // YUV_422P_U16
                    VK_FORMAT_UNDEFINED, // YUV_444P_U16

                    VK_FORMAT_UNDEFINED, // YUV_420SP_U8
                    VK_FORMAT_UNDEFINED, // YUV_420SP_U16

                    VK_FORMAT_UNDEFINED, // YUV_422SP_U8
                    VK_FORMAT_UNDEFINED, // YUV_422SP_U16

                    VK_FORMAT_UNDEFINED, // YUV_444SP_U8
                    VK_FORMAT_UNDEFINED, // YUV_444SP_U16

                    VK_FORMAT_R8G8B8A8_UNORM, // ARGB_4444_Premult

                    VK_FORMAT_UNDEFINED,  //
            };
            return data[static_cast<std::size_t>(type)];
        }

        bool TextureBorders::operator==(const TextureBorders& other) const
        {
            return U == other.U && V == other.V && W == other.W;
        }

        bool TextureBorders::operator!=(const TextureBorders& other) const
        {
            return !(*this == other);
        }

        bool TextureOptions::operator==(const TextureOptions& other) const
        {
            return filters == other.filters && tiling == other.tiling &&
                borders == other.borders && usage == other.usage &&
                samples == other.samples;
        }

        bool TextureOptions::operator!=(const TextureOptions& other) const
        {
            return !(*this == other);
        }

        VkFilter getTextureFilter(timeline::ImageFilter value)
        {
            const std::array<
                VkFilter,
                static_cast<std::size_t>(timeline::ImageFilter::Count)>
                data = {VK_FILTER_NEAREST, VK_FILTER_LINEAR};
            return data[static_cast<std::size_t>(value)];
        }

        namespace
        {
            std::atomic<size_t> objectCount = 0;
            std::atomic<size_t> totalByteCount = 0;
        }

        size_t Texture::getTotalByteCount()
        {
            return totalByteCount;
        }

        size_t Texture::getObjectCount()
        {
            return objectCount;
        }


        namespace
        {
            // One-shot submission used only by the slow paths (no upload
            // context).  Waits on a fence for just this submission instead of
            // draining the whole queue.
            VkCommandBuffer oneShotBegin(Fl_Vk_Context& ctx, VkCommandPool& pool)
            {
                if (pool == VK_NULL_HANDLE)
                {
                    VkCommandPoolCreateInfo poolInfo{};
                    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                    poolInfo.queueFamilyIndex = ctx.queueFamilyIndex;
                    poolInfo.flags =
                        VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
                        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
                    VK_CHECK(vkCreateCommandPool(
                        ctx.device, &poolInfo, nullptr, &pool));
                }

                VkCommandBufferAllocateInfo allocInfo{};
                allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                allocInfo.commandPool = pool;
                allocInfo.commandBufferCount = 1;

                VkCommandBuffer cmd = VK_NULL_HANDLE;
                VK_CHECK(vkAllocateCommandBuffers(ctx.device, &allocInfo, &cmd));

                VkCommandBufferBeginInfo beginInfo{};
                beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                VK_CHECK(vkBeginCommandBuffer(cmd, &beginInfo));
                return cmd;
            }

            void oneShotSubmit(Fl_Vk_Context& ctx, VkCommandBuffer cmd,
                               VkCommandPool pool, VkFence& fence)
            {
                VK_CHECK(vkEndCommandBuffer(cmd));

                if (fence == VK_NULL_HANDLE)
                {
                    VkFenceCreateInfo fenceInfo{};
                    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                    VK_CHECK(vkCreateFence(ctx.device, &fenceInfo, nullptr, &fence));
                }
                else
                {
                    VK_CHECK(vkResetFences(ctx.device, 1, &fence));
                }

                VkSubmitInfo submitInfo{};
                submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submitInfo.commandBufferCount = 1;
                submitInfo.pCommandBuffers = &cmd;
                {
                    // Hold the queue lock only for the submit, not the wait.
                    std::lock_guard<std::mutex> lock(ctx.queue_mutex());
                    VK_CHECK(vkQueueSubmit(ctx.queue(), 1, &submitInfo, fence));
                }
                VK_CHECK(vkWaitForFences(
                    ctx.device, 1, &fence, VK_TRUE, UINT64_MAX));

                vkFreeCommandBuffers(ctx.device, pool, 1, &cmd);
            }

            // Source stage for the barrier that precedes a synchronous
            // upload into an image that may still be sampled by frames
            // already submitted on the queue.  A TOP_OF_PIPE source stage
            // creates no dependency on those reads, so the layout change
            // and the copy could overwrite texels still being sampled.
            VkPipelineStageFlags uploadSrcStage(VkImageLayout current)
            {
                if (current == VK_IMAGE_LAYOUT_UNDEFINED)
                    return VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                return VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                       VK_PIPELINE_STAGE_TRANSFER_BIT;
            }

            template <typename T>
            void padRgbToRgba(const void* src, void* dst, size_t pixelCount,
                              T alpha)
            {
                const T* s = static_cast<const T*>(src);
                T* d = static_cast<T*>(dst);
                for (size_t i = 0; i < pixelCount; ++i)
                {
                    d[i * 4 + 0] = s[i * 3 + 0];
                    d[i * 4 + 1] = s[i * 3 + 1];
                    d[i * 4 + 2] = s[i * 3 + 2];
                    d[i * 4 + 3] = alpha;
                }
            }

            // rgbaType is the (already widened) destination pixel type.
            void padRgbToRgba(image::PixelType rgbaType, const void* src,
                              void* dst, size_t pixelCount)
            {
                switch (rgbaType)
                {
                case image::PixelType::RGBA_F32:
                    padRgbToRgba<float>(src, dst, pixelCount, 1.F);
                    break;
                case image::PixelType::RGBA_F16:
                    padRgbToRgba<uint16_t>(src, dst, pixelCount, 0x3C00);
                    break;
                case image::PixelType::RGBA_U16:
                    padRgbToRgba<uint16_t>(src, dst, pixelCount, 65535);
                    break;
                case image::PixelType::RGBA_U8:
                    padRgbToRgba<uint8_t>(src, dst, pixelCount, 255);
                    break;
                default:
                    throw std::runtime_error(
                        "Unknown pixel type for RGB->RGBA conversion");
                }
            }

            // Restores the upload context when a fallback path returns or
            // throws.
            struct ContextGuard
            {
                VkCommandBuffer& cmd;
                StagingArena*& arena;
                VkCommandBuffer savedCmd;
                StagingArena* savedArena;
                ContextGuard(VkCommandBuffer& c, StagingArena*& a) :
                    cmd(c), arena(a), savedCmd(c), savedArena(a)
                {
                    cmd = VK_NULL_HANDLE;
                    arena = nullptr;
                }
                ~ContextGuard()
                {
                    cmd = savedCmd;
                    arena = savedArena;
                }
            };
        }

        std::unique_ptr<SamplersCache> Texture::samplersCache;

        struct Texture::Private
        {
            image::Info info;

            TextureOptions options;

            std::string name;
            uint32_t arrayLayers = 1; // unused.

            VkImageLayout currentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VkMemoryMapFlags memoryFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

            VkImageType imageType = VK_IMAGE_TYPE_2D;
            uint32_t depth = 1;
            VkImage image = VK_NULL_HANDLE;

            VmaAllocation allocation = VK_NULL_HANDLE;

            VkCommandPool commandPool = VK_NULL_HANDLE;

            VkCommandBuffer cmd = VK_NULL_HANDLE;
            StagingArena* arena = nullptr;

            VkImageView imageView = VK_NULL_HANDLE;
            VkSampler sampler = VK_NULL_HANDLE;
            VkFence uploadFence = VK_NULL_HANDLE;

            VkFormat format = VK_FORMAT_UNDEFINED;
            VkFormat internalFormat = VK_FORMAT_UNDEFINED;

            bool hostVisible = true;
            bool needPadRgbToRgba = false;

        };

        void
        Texture::_init(const image::Info& info, const TextureOptions& options)
        {
            TLRENDER_P();
            p.info = info;
            if (!p.info.isValid())
            {
                throw std::runtime_error("Invalid texture");
            }
            p.format = p.internalFormat = getTextureFormat(info.pixelType);
            p.options = options;

            if (p.options.tiling == VK_IMAGE_TILING_OPTIMAL)
                p.memoryFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

            createImage();
            createImageView();
            createSampler();

            totalByteCount += getDataByteCount(p.imageType,
                                               p.info.size.w,
                                               p.info.size.h,
                                               p.depth,
                                               p.internalFormat);
            ++objectCount;
        }

        void Texture::_init(
            const VkImageType type,
            const uint32_t width, const uint32_t height, const uint32_t depth,
            const VkFormat format, const std::string& name,
            const TextureOptions& options)
        {
            TLRENDER_P();

            p.imageType = type;
            p.info.size.w = width;
            p.info.size.h = height;
            p.depth = depth;
            p.format = p.internalFormat = format;
            p.needPadRgbToRgba = false;
            p.options = options;
            p.name = name;

            // This is CRITICAL for Texture::copy logic to work with Staging Buffers.
            switch(format)
            {
            case VK_FORMAT_R32_SFLOAT:
                p.info.pixelType = image::PixelType::L_F32; // Assuming L_F32 maps to a single channel float in your enum
                break;
            case VK_FORMAT_R32G32B32A32_SFLOAT:
                p.info.pixelType = image::PixelType::RGBA_F32;
                break;
            case VK_FORMAT_R8_UNORM:
                p.info.pixelType = image::PixelType::L_U8;
                break;
            default:
                p.info.pixelType = image::PixelType::RGBA_F32;
                break;
            }

            switch(p.imageType)
            {
                //case VK_IMAGE_TYPE_2D: // [Fix 4] Allow 2D textures to be Optimal too
            case VK_IMAGE_TYPE_3D:
            case VK_IMAGE_TYPE_1D:
                p.options.tiling = VK_IMAGE_TILING_OPTIMAL;
                break;
            default:
                break;
            }

            if (p.options.tiling == VK_IMAGE_TILING_OPTIMAL)
                p.memoryFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

            createImage();
            createImageView();
            createSampler();

            totalByteCount += getDataByteCount(p.imageType,
                                               p.info.size.w,
                                               p.info.size.h,
                                               p.depth,
                                               p.internalFormat);
            ++objectCount;
        }

        Texture::Texture(Fl_Vk_Context& context) :
            _p(new Private),
            ctx(context)
        {
            if (!samplersCache)
            {
                samplersCache = std::make_unique<SamplersCache>(ctx.device);
            }
        }

        Texture::~Texture()
        {
            TLRENDER_P();

            VkDevice device = ctx.device;

            if (p.imageView != VK_NULL_HANDLE)
            {
                vkDestroyImageView(device, p.imageView, nullptr);
            }

            vmaDestroyImage(ctx.allocator, p.image, p.allocation);

            if (p.commandPool != VK_NULL_HANDLE)
                vkDestroyCommandPool(device, p.commandPool, nullptr);
            if (p.uploadFence != VK_NULL_HANDLE)
                vkDestroyFence(device, p.uploadFence, nullptr);


            totalByteCount -= getDataByteCount(p.imageType,
                                               p.info.size.w,
                                               p.info.size.h,
                                               p.depth,
                                               p.internalFormat);
            --objectCount;
            if (objectCount == 0)
            {
                samplersCache.reset();
            }
        }

        std::shared_ptr<Texture> Texture::create(
            Fl_Vk_Context& ctx, const image::Info& info,
            const TextureOptions& options)
        {
            auto out = std::shared_ptr<Texture>(new Texture(ctx));
            out->_init(info, options);
            return out;
        }

        std::shared_ptr<Texture> Texture::create(
            Fl_Vk_Context& ctx, const VkImageType type, const uint32_t width,
            const uint32_t height, const uint32_t depth, const VkFormat format,
            const std::string& name, const TextureOptions& options)
        {
            auto out = std::shared_ptr<Texture>(new Texture(ctx));
            out->_init(type, width, height, depth, format, name, options);
            return out;
        }

        const image::Info& Texture::getInfo() const
        {
            return _p->info;
        }

        const image::Size& Texture::getSize() const
        {
            return _p->info.size;
        }

        int Texture::getWidth() const
        {
            return _p->info.size.w;
        }

        int Texture::getHeight() const
        {
            return _p->info.size.h;
        }

        int Texture::getDepth() const
        {
            return _p->depth;
        }

        image::PixelType Texture::getPixelType() const
        {
            return _p->info.pixelType;
        }

        const std::string& Texture::getName() const
        {
            return _p->name;
        }

        VkFormat Texture::getSourceFormat() const
        {
            return _p->format;
        }

        VkFormat Texture::getInternalFormat() const
        {
            return _p->internalFormat;
        }

        VkImageView Texture::getImageView() const
        {
            return _p->imageView;
        }

        VkSampler Texture::getSampler() const
        {
            return _p->sampler;
        }

        VkImage Texture::getImage() const
        {
            return _p->image;
        }

        VkDescriptorImageInfo Texture::getDescriptorInfo() const
        {
            TLRENDER_P();

            VkDescriptorImageInfo out = {};
            out.sampler = p.sampler;
            out.imageView = p.imageView;
            out.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            return out;
        }

        VkImageLayout Texture::getImageLayout() const
        {
            return _p->currentLayout;
        }

        void Texture::transition(
            VkCommandBuffer cmd,
            VkImageLayout newLayout, VkAccessFlags srcAccessMask,
            VkPipelineStageFlags srcStageMask, VkAccessFlags dstAccessMask,
            VkPipelineStageFlags dstStageMask)
        {
            TLRENDER_P();

            if (newLayout == p.currentLayout)
                return;

            VkDevice device = ctx.device;


            // Determine proper masks
            if (p.currentLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
                newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
                srcAccessMask = 0;
                dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                srcStageMask = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
            }
            else if (p.currentLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
                     newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                srcAccessMask = 0;
                dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                srcStageMask  = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            }
            else if (p.currentLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
                     newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                srcAccessMask = 0;
                dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                srcStageMask = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            }
            else if (p.currentLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
                     newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
                dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            }
            else if (p.currentLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
                     newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
                dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            }

            VkImageMemoryBarrier barrier = {};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.oldLayout = p.currentLayout;
            barrier.newLayout = newLayout;
            barrier.srcAccessMask = srcAccessMask;
            barrier.dstAccessMask = dstAccessMask;
            barrier.image = p.image;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.baseMipLevel = 0;
            barrier.subresourceRange.levelCount = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount = 1;

            if (p.imageType == VK_IMAGE_TYPE_3D)
                barrier.subresourceRange.layerCount = 1;
            else
                barrier.subresourceRange.layerCount = p.arrayLayers;

            vkCmdPipelineBarrier(
                cmd, srcStageMask, dstStageMask, 0, 0, nullptr, 0, nullptr, 1,
                &barrier);

            p.currentLayout = newLayout;
        }

        void Texture::transitionToShaderRead(VkCommandBuffer cmd)
        {
            transition(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       VK_ACCESS_SHADER_READ_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        }

        void Texture::transitionToColorAttachment(VkCommandBuffer cmd)
        {
            transition(cmd, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       VK_ACCESS_SHADER_READ_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        }

        void Texture::setRGBToRGBA(bool value)
        {
            TLRENDER_P();
            p.needPadRgbToRgba = value;
        }

        void Texture::setUploadContext(VkCommandBuffer cmd, StagingArena* arena)
        {
            TLRENDER_P();
            p.cmd   = cmd;
            p.arena = arena;
        }

        void Texture::copy(const std::shared_ptr<image::Image>& data, int x, int y)
        {
            TLRENDER_P();

            const auto& info = data->getInfo();
            const uint8_t* srcData = data->getData();
            const std::size_t size = data->getDataByteCount();

            VkDevice device = ctx.device;
            VkQueue queue = ctx.queue();

            // Create staging buffer
            VkBuffer stagingBuffer;
            VmaAllocation stagingAllocation;

            // We may need a larger staging buffer if we are converting formats
            size_t bufferSize = size;
            if (p.needPadRgbToRgba)
            {
                size_t pixelCount = static_cast<size_t>(p.info.size.w) * p.info.size.h;
                size_t dstPixelBytes = getDataByteCount(p.imageType, p.info.size.w, p.info.size.h, p.depth, p.internalFormat) / pixelCount;
                bufferSize = pixelCount * dstPixelBytes;
            }

            VkBufferCreateInfo bufInfo = {};
            bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bufInfo.size = bufferSize;
            bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

            VmaAllocationCreateInfo allocInfo = {};
            allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                              VMA_ALLOCATION_CREATE_MAPPED_BIT; // Map automatically

            VK_CHECK(vmaCreateBuffer(ctx.allocator, &bufInfo, &allocInfo,
                                     &stagingBuffer, &stagingAllocation, nullptr));
#ifndef NDEBUG
            vmaSetAllocationName(ctx.allocator, stagingAllocation,
                                 "Texture Copy Buffer 1");
#endif

            // Copy image data to buffer, respecting alignment AND
            // format conversion
            void* mapped;
            VK_CHECK(vmaMapMemory(ctx.allocator, stagingAllocation, &mapped));

            // Check if we need to convert from 3-channel to 4-channel float
            if (p.needPadRgbToRgba)
            {
                 // Compute new buffer size for RGBA
                size_t pixelCount = static_cast<size_t>(p.info.size.w) * p.info.size.h;
                size_t dstPixelBytes = 4 * (image::getBitDepth(p.info.pixelType)/8); // careful to pick dest bit depth
                size_t bufferSize = pixelCount * dstPixelBytes;


                if (p.info.pixelType == image::PixelType::RGBA_U8)
                {
                    const uint8_t* s = reinterpret_cast<const uint8_t*>(srcData);
                    uint8_t* d = reinterpret_cast<uint8_t*>(mapped);
                    for (size_t i = 0; i < pixelCount; ++i)
                    {
                        *d++ = *s++; // R
                        *d++ = *s++; // G
                        *d++ = *s++; // B
                        *d++ = 255;  // A
                    }
                }
                if (p.info.pixelType == image::PixelType::RGBA_U16)
                {
                    const uint16_t* s = reinterpret_cast<const uint16_t*>(srcData);
                    uint16_t* d = reinterpret_cast<uint16_t*>(mapped);
                    for (size_t i = 0; i < pixelCount; ++i)
                    {
                        *d++ = *s++; // R
                        *d++ = *s++; // G
                        *d++ = *s++; // B
                        *d++ = 65535;  // A
                    }
                }
                else if (p.info.pixelType == image::PixelType::RGB_F16)
                {
                    const uint16_t* s = reinterpret_cast<const uint16_t*>(srcData);
                    uint16_t* d = reinterpret_cast<uint16_t*>(mapped);
                    for (size_t i = 0; i < pixelCount; ++i)
                    {
                        *d++ = *s++; // R
                        *d++ = *s++; // G
                        *d++ = *s++; // B
                        *d++ = 0x3C00; // A = 1.0f in half (implement helper)
                    }
                }
                else if (p.info.pixelType == image::PixelType::RGB_F32)
                {
                    const float* s = reinterpret_cast<const float*>(srcData);
                    float* d = reinterpret_cast<float*>(mapped);
                    for (size_t i = 0; i < pixelCount; ++i)
                    {
                        *d++ = *s++; // R
                        *d++ = *s++; // G
                        *d++ = *s++; // B
                        *d++ = 1.0f; // A
                    }
                }
                else
                {
                    throw std::runtime_error("Unsupported pixel type for RGB to RGBA conversion");
                }
            }
            else
            {
                // 2. Fix the manual copy alignment
                // We must ensure the destination buffer layout matches what we tell Vulkan later
                size_t pixelSize = image::getBitDepth(info.pixelType) / 8 *
                                   image::getChannelCount(info.pixelType);
                size_t srcRowBytes = info.size.w * pixelSize;

                // Use a standard 4-byte or pixel-size alignment if
                // info.layout.alignment is unreliable
                size_t alignment = std::max((size_t)info.layout.alignment,
                                            pixelSize);
                size_t dstRowBytes = (srcRowBytes + alignment - 1) & ~(alignment - 1);
                if (srcRowBytes == dstRowBytes) {
                    std::memcpy(mapped, srcData, size);
                } else {
                    for (uint32_t y = 0; y < info.size.h; ++y) {
                        std::memcpy(
                            static_cast<uint8_t*>(mapped) + y * dstRowBytes,
                            srcData + y * srcRowBytes,
                            srcRowBytes);
                    }
                }
            }
            vmaUnmapMemory(ctx.allocator, stagingAllocation);
            vmaFlushAllocation(ctx.allocator, stagingAllocation, 0,
                               VK_WHOLE_SIZE);

            // Begin command buffer
            VkCommandBuffer cmd = oneShotBegin(ctx, p.commandPool);

            // Transition image to transfer dst
            transition(cmd,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_NONE,
                       uploadSrcStage(p.currentLayout),
                       VK_ACCESS_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT);

            // Prepare region copy
            VkBufferImageCopy region = {};
            region.bufferOffset = 0;

            // This MUST match the stride of the data we just wrote into the
            // buffer
            size_t pixelSize = image::getBitDepth(info.pixelType) / 8 *
                               image::getChannelCount(info.pixelType);
            size_t alignment = std::max((size_t)info.layout.alignment,
                                        pixelSize);

            // If the buffer is tightly packed, bufferRowLength should be 0 or
            // the width.
            // If it's padded, it MUST be the width in pixels (not bytes).
            uint32_t strideInPixels = (uint32_t)(( (info.size.w * pixelSize) +
                                                   alignment - 1) & ~(alignment - 1)) / pixelSize;

            region.bufferRowLength = (strideInPixels > (uint32_t)info.size.w) ?
                                     strideInPixels : 0;
            region.bufferImageHeight = 0;

            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel = 0;
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount = 1;

            region.imageOffset = {x, y, 0};
            region.imageExtent = {
                static_cast<uint32_t>(info.size.w),
                static_cast<uint32_t>(info.size.h),
                1};

            vkCmdCopyBufferToImage(
                cmd, stagingBuffer, p.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1, &region);

            // Transition to shader-readable
            transition(cmd,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_ACCESS_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_ACCESS_SHADER_READ_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

            oneShotSubmit(ctx, cmd, p.commandPool, p.uploadFence);

            vmaDestroyBuffer(ctx.allocator, stagingBuffer, stagingAllocation);

            p.currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        void Texture::copy(const uint8_t* upload, const std::size_t size,
                           const int rowPitch)
        {
            TLRENDER_P();

            // Frame upload context set: record into the frame's command buffer
            // (no submit, no wait).  Never use the host-mapped path here, as
            // the GPU may still be sampling this image from a previous frame.
            if (p.cmd != VK_NULL_HANDLE && p.arena)
            {
                copy(p.cmd, upload, size, rowPitch);
                return;
            }

            uint8_t* data = const_cast<uint8_t*>(upload);

            // Assuming 'data' is a pointer to your tightly packed
            // source pixel data
            size_t pixel_size =
                image::getBitDepth(p.info.pixelType) / 8 *
                image::getChannelCount(p.info.pixelType);
            if (p.info.pixelType == image::PixelType::RGB_U10)
            {
                pixel_size = sizeof(uint32_t);
            }

            VkDevice device = ctx.device;
            VkPhysicalDevice gpu = ctx.gpu;
            VkQueue queue = ctx.queue();

            // First, check if the memory is host visible
            VkMemoryRequirements memReqs;
            vkGetImageMemoryRequirements(device, p.image, &memReqs);


            // Fast-path condition:
            // - Memory must be Host Visible
            // - Tiling must be Linear (Optimal tiling cannot be memcpied directly)
            bool canDirectMap = (p.memoryFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                                (p.options.tiling == VK_IMAGE_TILING_LINEAR);

            if (canDirectMap)
            {
                VkImageSubresource subresource = {};
                subresource.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT; // Or appropriate aspect
                subresource.mipLevel = 0;      // The mip level you are mapping
                subresource.arrayLayer = 0; // The array layer you are mapping

                VkSubresourceLayout subresourceLayout;
                vkGetImageSubresourceLayout(
                    device, p.image, &subresource, &subresourceLayout);

                void* mapped;
                if (rowPitch == 0 && size == subresourceLayout.size)
                {
                    // Host-visible upload (like glTexSubImage2D)
                    VK_CHECK(vmaMapMemory(ctx.allocator, p.allocation, &mapped));
                    std::memcpy(mapped, data, size);
                    vmaUnmapMemory(ctx.allocator, p.allocation);
                    vmaFlushAllocation(ctx.allocator, p.allocation, 0,
                                       VK_WHOLE_SIZE); // Ensure flush
                }
                else
                {
                    VK_CHECK(vmaMapMemory(ctx.allocator, p.allocation,
                                          &mapped));


                    const uint32_t src_row_pitch = rowPitch > 0 ? rowPitch : (p.info.size.w * pixel_size);
                    const uint32_t dst_row_size = p.info.size.w * pixel_size;

                    if (p.needPadRgbToRgba)
                    {
                        const size_t pixelCount = static_cast<size_t>(p.info.size.w) * p.info.size.h;

                        switch(p.info.pixelType)
                        {
                        case image::PixelType::RGBA_F32:
                        {
                            const float* s = reinterpret_cast<const float*>(data);
                            float* d = reinterpret_cast<float*>(mapped);
                            for (size_t i = 0; i < pixelCount; ++i)
                            {
                                d[i * 4 + 0] = s[i * 3 + 0]; // R
                                d[i * 4 + 1] = s[i * 3 + 1]; // G
                                d[i * 4 + 2] = s[i * 3 + 2]; // B
                                d[i * 4 + 3] = 1.0f;         // A
                            }
                            break;
                        }
                        case image::PixelType::RGBA_F16:
                        {
                            const uint16_t* s = reinterpret_cast<const uint16_t*>(data);
                            uint16_t* d = reinterpret_cast<uint16_t*>(mapped);
                            for (size_t i = 0; i < pixelCount; ++i)
                            {
                                d[i * 4 + 0] = s[i * 3 + 0]; // R
                                d[i * 4 + 1] = s[i * 3 + 1]; // G
                                d[i * 4 + 2] = s[i * 3 + 2]; // B
                                d[i * 4 + 3] = 0x3C00;         // A
                            }
                            break;
                        }
                        case image::PixelType::RGBA_U16:
                        {
                            const uint16_t* s = reinterpret_cast<const uint16_t*>(data);
                            uint16_t* d = reinterpret_cast<uint16_t*>(mapped);
                            for (size_t i = 0; i < pixelCount; ++i)
                            {
                                d[i * 4 + 0] = s[i * 3 + 0]; // R
                                d[i * 4 + 1] = s[i * 3 + 1]; // G
                                d[i * 4 + 2] = s[i * 3 + 2]; // B
                                d[i * 4 + 3] = 65535;         // A
                            }
                            break;
                        }
                        case image::PixelType::RGBA_U8:
                        {
                            const uint8_t* s = reinterpret_cast<const uint8_t*>(data);
                            uint8_t* d = reinterpret_cast<uint8_t*>(mapped);
                            for (size_t i = 0; i < pixelCount; ++i)
                            {
                                d[i * 4 + 0] = s[i * 3 + 0]; // R
                                d[i * 4 + 1] = s[i * 3 + 1]; // G
                                d[i * 4 + 2] = s[i * 3 + 2]; // B
                                d[i * 4 + 3] = 255;          // A
                            }
                            break;
                        }
                        default:
                            throw std::runtime_error("Unknown pixel type for RGB->RGBA conversion");
                        }
                    }
                    else
                    {
                        for (uint32_t y = 0; y < static_cast<uint32_t>(p.info.size.h); ++y)
                        {
                            const void* src_row = static_cast<const uint8_t*>(data) + y * src_row_pitch;
                            void* dst_row = static_cast<uint8_t*>(mapped) + y * subresourceLayout.rowPitch;
                            std::memcpy(dst_row, src_row, dst_row_size);
                        }
                    }

                    vmaUnmapMemory(ctx.allocator, p.allocation);
                    vmaFlushAllocation(ctx.allocator, p.allocation, 0, VK_WHOLE_SIZE);
                }

                // We must transition the image layout so the shader can
                // read it.
                // Even though we wrote the data via CPU, the GPU state machine
                // still thinks the image is UNDEFINED.

                VkCommandBuffer cmd = oneShotBegin(ctx, p.commandPool);

                transition(cmd,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_ACCESS_HOST_WRITE_BIT, // We just wrote to it from Host
                           VK_PIPELINE_STAGE_HOST_BIT,  // From the Host stage
                           VK_ACCESS_SHADER_READ_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

                oneShotSubmit(ctx, cmd, p.commandPool, p.uploadFence);

                // Update the tracked layout state
                p.currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }
            else
            {
                // Use a staging buffer
                VkBuffer stagingBuffer;

                // Calculate buffer size, accounting for format conversion
                size_t bufferSize = size;
                if (p.needPadRgbToRgba)
                {
                    size_t pixelCount = static_cast<size_t>(p.info.size.w) * p.info.size.h;
                    size_t dstPixelBytes = getDataByteCount(p.imageType, p.info.size.w, p.info.size.h, p.depth, p.internalFormat) / pixelCount;
                    bufferSize = pixelCount * dstPixelBytes;
                }

                VkBufferCreateInfo bufInfo = {};
                bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                bufInfo.size = bufferSize;
                bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

                VmaAllocation stagingAllocation;
                VmaAllocationCreateInfo allocInfo = {};

                allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
                allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                  VMA_ALLOCATION_CREATE_MAPPED_BIT; // Map automatically

                VK_CHECK(vmaCreateBuffer(ctx.allocator, &bufInfo, &allocInfo,
                                         &stagingBuffer, &stagingAllocation,
                                         nullptr));

#ifndef NDEBUG
                vmaSetAllocationName(ctx.allocator, stagingAllocation,
                                     "Texture Copy Buffer 2");
#endif

                void* mapped;
                VK_CHECK(vmaMapMemory(ctx.allocator, stagingAllocation,
                                      &mapped));

                if (p.needPadRgbToRgba &&
                    p.info.pixelType == image::PixelType::RGBA_F32)
                {
                    size_t pixelCount = static_cast<size_t>(p.info.size.w) * p.info.size.h;
                    const float* s = reinterpret_cast<const float*>(data);
                    float* d = reinterpret_cast<float*>(mapped);
                    for (size_t i = 0; i < pixelCount; ++i)
                    {
                        d[i * 4 + 0] = s[i * 3 + 0]; // R
                        d[i * 4 + 1] = s[i * 3 + 1]; // G
                        d[i * 4 + 2] = s[i * 3 + 2]; // B
                        d[i * 4 + 3] = 1.0f;         // A
                    }
                }
                else
                {
                    std::memcpy(mapped, data, size);
                }

                vmaUnmapMemory(ctx.allocator, stagingAllocation);
                vmaFlushAllocation(ctx.allocator, stagingAllocation, 0,
                                   VK_WHOLE_SIZE);

                // Transition image for copy
                VkCommandBuffer cmd =
                    oneShotBegin(ctx, p.commandPool);

                transition(
                    cmd,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_NONE,
                    uploadSrcStage(p.currentLayout),
                    VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT);

                // Copy from staging buffer to image

                VkBufferImageCopy region = {};
                region.bufferOffset = 0;
                region.bufferRowLength = 0;
                region.bufferImageHeight = 0;

                region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                region.imageSubresource.mipLevel = 0;
                region.imageSubresource.baseArrayLayer = 0;
                region.imageSubresource.layerCount = 1;

                region.imageOffset = {0, 0, 0};
                region.imageExtent = {
                    static_cast<uint32_t>(p.info.size.w),
                    static_cast<uint32_t>(p.info.size.h), p.depth};

                vkCmdCopyBufferToImage(
                    cmd, stagingBuffer, p.image,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);


                // Transition back to shader layout
                transition(
                    cmd,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);


                oneShotSubmit(ctx, cmd, p.commandPool, p.uploadFence);

                vmaDestroyBuffer(ctx.allocator, stagingBuffer, stagingAllocation);

                p.currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }
        }

        void Texture::copy(const uint8_t* data, const image::Info& info,
                           const int rowPitch)
        {
            const size_t size = image::getDataByteCount(info);
            copy(data, size, rowPitch);
        }

        void Texture::copy(const std::shared_ptr<image::Image>& data)
        {
            TLRENDER_P();
            copy(data->getData(), data->getDataByteCount(), 0);
        }

        void Texture::copy(VkCommandBuffer cmd, const uint8_t* data,
                           size_t size, int rowPitch)
        {
            TLRENDER_P();

            const size_t w = p.info.size.w;
            const size_t h = p.info.size.h;

            size_t pixelSize = image::getBitDepth(p.info.pixelType) / 8 *
                               image::getChannelCount(p.info.pixelType);
            if (p.info.pixelType == image::PixelType::RGB_U10)
                pixelSize = sizeof(uint32_t);
            const size_t rowBytes = w * pixelSize;

            // How many bytes we need in the staging buffer.
            const bool repack = !p.needPadRgbToRgba && p.depth == 1 &&
                                rowPitch > 0 &&
                                static_cast<size_t>(rowPitch) != rowBytes;
            size_t stagingSize = size;
            if (p.needPadRgbToRgba)
                stagingSize = getDataByteCount(p.imageType, w, h, p.depth,
                                               p.internalFormat);
            else if (repack)
                stagingSize = rowBytes * h;

            uint8_t* dst = nullptr;
            VkDeviceSize offset = 0;
            if (cmd == VK_NULL_HANDLE || !p.arena ||
                !p.arena->alloc(stagingSize, dst, offset))
            {
                // No context or the arena is full: use the slow synchronous
                // path.  The guard stops copy() from redirecting back here.
                ContextGuard guard(p.cmd, p.arena);
                copy(data, size, rowPitch);
                return;
            }

            // Fill the staging memory: tightly packed, RGB->RGBA widened.
            if (p.needPadRgbToRgba)
            {
                padRgbToRgba(p.info.pixelType, data, dst, w * h);
            }
            else if (repack)
            {
                for (size_t y = 0; y < h; ++y)
                    std::memcpy(dst + y * rowBytes,
                                data + y * static_cast<size_t>(rowPitch),
                                rowBytes);
            }
            else
            {
                std::memcpy(dst, data, size);
            }
            p.arena->flush(offset, stagingSize);

            const VkImageSubresourceRange range = {
                VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

            // The whole image is overwritten, so the old contents are
            // discarded (oldLayout UNDEFINED).  The execution dependency makes
            // the write wait for any earlier frame still sampling the image.
            VkImageMemoryBarrier toDst{};
            toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            toDst.srcAccessMask = 0;
            toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toDst.image = p.image;
            toDst.subresourceRange = range;
            vkCmdPipelineBarrier(
                cmd,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                &toDst);

            VkBufferImageCopy region{};
            region.bufferOffset = offset;
            region.bufferRowLength = 0;   // tightly packed
            region.bufferImageHeight = 0;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageOffset = {0, 0, 0};
            region.imageExtent = {static_cast<uint32_t>(w),
                                  static_cast<uint32_t>(h), p.depth};
            vkCmdCopyBufferToImage(cmd, p.arena->buffer(), p.image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                   &region);

            VkImageMemoryBarrier toRead = toDst;
            toRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            toRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vkCmdPipelineBarrier(
                cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &toRead);

            p.currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        void Texture::createImage()
        {
            TLRENDER_P();

            VkPhysicalDeviceImageFormatInfo2 formatInfo = {};
            formatInfo.sType =
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
            formatInfo.format = p.format;
            formatInfo.type = p.imageType;
            formatInfo.tiling = p.options.tiling;
            formatInfo.usage = p.options.usage;
            formatInfo.flags = 0;

            VkImageFormatProperties2 imageProperties = {};
            imageProperties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;

            VkPhysicalDevice gpu = ctx.gpu;

            VkResult result = vkGetPhysicalDeviceImageFormatProperties2(
                gpu, &formatInfo, &imageProperties);

            if (result != VK_SUCCESS)
            {
                switch (p.format)
                {
                case VK_FORMAT_R8G8B8_UNORM:
                    p.internalFormat = VK_FORMAT_R8G8B8A8_UNORM;
                    p.info.pixelType = image::PixelType::RGBA_U8;
                    p.needPadRgbToRgba = true;
                    break;
                case VK_FORMAT_R16G16B16_UNORM:
                    p.internalFormat = VK_FORMAT_R16G16B16A16_UNORM;
                    p.info.pixelType = image::PixelType::RGBA_U16;
                    p.needPadRgbToRgba = true;
                    break;
                case VK_FORMAT_R16G16B16_SFLOAT:
                    p.internalFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
                    p.info.pixelType = image::PixelType::RGBA_F16;
                    p.options.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
                    p.needPadRgbToRgba = true;
                    break;
                case VK_FORMAT_R32G32B32_SFLOAT:
                    p.internalFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
                    p.info.pixelType = image::PixelType::RGBA_F32;
                    p.options.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
                    p.needPadRgbToRgba = true;
                    break;
                default:
                    std::string err = "tl::vlk::Texture Invalid VK_FORMAT: ";
                    throw std::runtime_error(err + string_VkFormat(p.format));
                    break;
                }

                // Verify the fallback format is supported
                formatInfo.format = p.internalFormat;
                result = vkGetPhysicalDeviceImageFormatProperties2(gpu,
                                                                   &formatInfo,
                                                                   &imageProperties);
                if (result != VK_SUCCESS)
                {
                    std::string err = "tl::vlk::Texture Fallback format not supported: ";
                    throw std::runtime_error(err + string_VkFormat(p.internalFormat));
                }

            }

            VkImageCreateInfo imageInfo = {};
            imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            imageInfo.imageType = p.imageType;
            imageInfo.extent.width = p.info.size.w;
            imageInfo.extent.height = p.info.size.h;
            imageInfo.extent.depth = p.depth == 0 ? p.depth = 1 : p.depth;
            imageInfo.mipLevels = 1;
            imageInfo.arrayLayers = p.arrayLayers;
            imageInfo.format = p.internalFormat;
            imageInfo.tiling = p.options.tiling;
            imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            imageInfo.usage = p.options.usage;
            imageInfo.samples = p.options.samples;
            imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

            VmaAllocationCreateInfo allocInfo = {};
            allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;

            if (p.memoryFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) {
                // Usually for textures that stay on GPU.
                // VMA will prefer DEVICE_LOCAL memory.
                allocInfo.usage    = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                allocInfo.priority = 1.0f;
            } else {
                // For staging buffers or dynamic textures.
                // This ensures CPU can write to it and it's visible to GPU.
                allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                  VMA_ALLOCATION_CREATE_MAPPED_BIT;
            }

            VK_CHECK(vmaCreateImage(ctx.allocator, &imageInfo, &allocInfo,
                                    &p.image, &p.allocation, nullptr));

#ifndef NDEBUG
            vmaSetAllocationName(ctx.allocator, p.allocation,
                                 "Texture createImage");
#endif
        }

        void Texture::createImageView()
        {
            TLRENDER_P();

            VkDevice device = ctx.device;

            VkImageViewCreateInfo viewInfo{};
            viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            viewInfo.image = p.image;

            switch (p.imageType)
            {
            case VK_IMAGE_TYPE_1D:
                viewInfo.viewType = VK_IMAGE_VIEW_TYPE_1D;
                break;
            case VK_IMAGE_TYPE_2D:
                viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
                break;
            case VK_IMAGE_TYPE_3D:
                viewInfo.viewType = VK_IMAGE_VIEW_TYPE_3D;
                break;
            default:
                viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
                break;
            }

            viewInfo.format = p.internalFormat;
            viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            viewInfo.subresourceRange.baseMipLevel = 0;
            viewInfo.subresourceRange.levelCount = 1;
            viewInfo.subresourceRange.baseArrayLayer = 0;
            viewInfo.subresourceRange.layerCount = 1;

            VK_CHECK(
                vkCreateImageView(device, &viewInfo, nullptr, &p.imageView));
        }

        void Texture::createCommandPool()
        {
            TLRENDER_P();

            VkDevice device = ctx.device;

            // Per-thread command pool
            VkCommandPoolCreateInfo poolInfo{};
            poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            poolInfo.queueFamilyIndex = ctx.queueFamilyIndex;
            poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

            vkCreateCommandPool(device, &poolInfo, nullptr, &p.commandPool);
        }

        void Texture::createSampler()
        {
            TLRENDER_P();

            VkDevice device = ctx.device;

            VkSamplerCreateInfo samplerInfo{};
            samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            samplerInfo.magFilter = getTextureFilter(p.options.filters.magnify);
            samplerInfo.minFilter = getTextureFilter(p.options.filters.minify);
            samplerInfo.addressModeU = getTextureBorder(p.options.borders.U);
            samplerInfo.addressModeV = getTextureBorder(p.options.borders.V);
            samplerInfo.addressModeW = getTextureBorder(p.options.borders.W);

            p.sampler = samplersCache->getOrCreateSampler(samplerInfo);
        }

        const TextureOptions& Texture::getOptions() const
        {
            return _p->options;
        }

        void Texture::setCurrentLayout(VkImageLayout value)
        {
            _p->currentLayout = value;
        }

        bool doCreate(
            const std::shared_ptr<Texture>& texture,
            const math::Size2i& size, const TextureOptions& options)
        {
            bool out = false;
            out |= size.isValid() && !texture;
            out |= size.isValid() && texture &&
                   (texture->getWidth() != size.w ||
                    texture->getHeight() != size.h);
            out |= texture && texture->getOptions() != options;
            return out;
        }
    } // namespace vlk
} // namespace tl
