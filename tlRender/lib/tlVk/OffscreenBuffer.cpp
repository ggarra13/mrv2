// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// Copyright (c) 2025-Present Gonzalo Garramuño
// All rights reserved.

#include <tlVk/OffscreenBuffer.h>

#include <tlVk/Vk.h>
#include <tlVk/Texture.h>
#include <tlVk/Util.h>

#include <tlCore/Error.h>
#include <tlCore/String.h>
#include <tlCore/StringFormat.h>

#include <FL/vk_enum_string_helper.h>
#include <FL/Fl_Vk_Utils.H>
#include <FL/vk_mem_alloc.h>

#include <array>
#include <atomic>
#include <initializer_list>
#include <sstream>
#include <iostream>

namespace tl
{
    namespace vlk
    {
        TLRENDER_ENUM_IMPL(OffscreenDepth, "None", "16", "24", "32");
        TLRENDER_ENUM_SERIALIZE_IMPL(OffscreenDepth);

        TLRENDER_ENUM_IMPL(OffscreenStencil, "None", "8");
        TLRENDER_ENUM_SERIALIZE_IMPL(OffscreenStencil);

        TLRENDER_ENUM_IMPL(OffscreenSampling, "None", "2", "4", "8", "16");
        TLRENDER_ENUM_SERIALIZE_IMPL(OffscreenSampling);

        namespace
        {
            void makeOffscreenDependencies(VkSubpassDependency deps[2],
                                           bool depth)
            {
                const VkPipelineStageFlags depthStages = depth ?
                                                         (VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                                          VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT) : 0;
                const VkAccessFlags depthAccess = depth ?
                                                  (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                                   VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) : 0;

                // Previous users of this buffer: earlier passes, sampling in a
                // shader, or a transfer (blit/copy).  The external scope covers
                // earlier command buffers in submission order too.
                deps[0] = {};
                deps[0].srcSubpass    = VK_SUBPASS_EXTERNAL;
                deps[0].dstSubpass    = 0;
                deps[0].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                        VK_PIPELINE_STAGE_TRANSFER_BIT | depthStages;
                deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                        VK_ACCESS_SHADER_READ_BIT |
                                        VK_ACCESS_TRANSFER_READ_BIT |
                                        VK_ACCESS_TRANSFER_WRITE_BIT |
                                        (depth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : 0);
                deps[0].dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                        depthStages;
                deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | depthAccess;

                // Later users: sampling the result, transfers, or another pass.
                deps[1] = {};
                deps[1].srcSubpass    = 0;
                deps[1].dstSubpass    = VK_SUBPASS_EXTERNAL;
                deps[1].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                        (depth ? VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT : 0);
                deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                        (depth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : 0);
                deps[1].dstStageMask  = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                        VK_PIPELINE_STAGE_TRANSFER_BIT |
                                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                        depthStages;
                deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT |
                                        VK_ACCESS_TRANSFER_READ_BIT |
                                        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | depthAccess;
            }

            VkSampleCountFlagBits getVulkanSamples(OffscreenSampling sampling)
            {
                VkSampleCountFlagBits out = VK_SAMPLE_COUNT_1_BIT;
                switch (sampling)
                {
                case OffscreenSampling::_2:
                    out = VK_SAMPLE_COUNT_2_BIT;
                    break;
                case OffscreenSampling::_4:
                    out = VK_SAMPLE_COUNT_4_BIT;
                    break;
                case OffscreenSampling::_8:
                    out = VK_SAMPLE_COUNT_8_BIT;
                    break;
                case OffscreenSampling::_16:
                    out = VK_SAMPLE_COUNT_16_BIT;
                    break;
                default:
                    break;
                }
                return out;
            }

            // Reverse of getVulkanSamples(), used to write a clamped sample
            // count back into OffscreenBufferOptions so every call site that
            // reads options.sampling (via getSampleCount()) automatically
            // sees the clamped value.
            OffscreenSampling getOffscreenSampling(VkSampleCountFlagBits samples)
            {
                switch (samples)
                {
                case VK_SAMPLE_COUNT_2_BIT:  return OffscreenSampling::_2;
                case VK_SAMPLE_COUNT_4_BIT:  return OffscreenSampling::_4;
                case VK_SAMPLE_COUNT_8_BIT:  return OffscreenSampling::_8;
                case VK_SAMPLE_COUNT_16_BIT: return OffscreenSampling::_16;
                default:                     return OffscreenSampling::kNone;
                }
            }
            // Clamps `requested` down to the highest sample count this
            // device guarantees for a framebuffer color attachment (and,
            // when `needsDepthStencil` is true, one that is *also*
            // supported for a depth/stencil attachment).
            //
            // The Vulkan 1.3 spec only guarantees VK_SAMPLE_COUNT_1_BIT.
            // Anything above that -- including the 8x/16x that desktop
            // NVIDIA/AMD GPUs commonly expose via
            // VkPhysicalDeviceLimits::framebufferColorSampleCounts /
            // framebufferDepthSampleCounts -- is optional and must be
            // queried rather than assumed.
            VkSampleCountFlagBits clampSampleCount(
                const VkPhysicalDeviceLimits& limits,
                VkSampleCountFlagBits requested, bool needsDepthStencil)
            {
                if (VK_SAMPLE_COUNT_1_BIT == requested)
                    return requested;

                VkSampleCountFlags supported =
                    limits.framebufferColorSampleCounts;
                if (needsDepthStencil)
                    supported &= limits.framebufferDepthSampleCounts;

                static const VkSampleCountFlagBits kDescending[] = {
                    VK_SAMPLE_COUNT_16_BIT, VK_SAMPLE_COUNT_8_BIT,
                    VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_2_BIT};

                for (VkSampleCountFlagBits candidate : kDescending)
                {
                    if (candidate <= requested && (supported & candidate))
                        return candidate;
                }
                return VK_SAMPLE_COUNT_1_BIT;
            }

            // Returns true if `format` supports `feature` for
            // VK_IMAGE_TILING_OPTIMAL on this physical device.
            // VK_FORMAT_UNDEFINED is never "supported".
            bool formatHasOptimalFeature(
                VkPhysicalDevice gpu, VkFormat format,
                VkFormatFeatureFlags feature)
            {
                if (VK_FORMAT_UNDEFINED == format)
                    return false;

                VkFormatProperties props{};
                vkGetPhysicalDeviceFormatProperties(gpu, format, &props);
                return (props.optimalTilingFeatures & feature) == feature;
            }

            // Returns the first candidate (in priority order) that supports
            // `feature` with optimal tiling, or VK_FORMAT_UNDEFINED if none
            // of them do.
            VkFormat pickSupportedFormat(
                VkPhysicalDevice gpu,
                const std::initializer_list<VkFormat>& candidates,
                VkFormatFeatureFlags feature)
            {
                for (VkFormat format : candidates)
                {
                    if (formatHasOptimalFeature(gpu, format, feature))
                        return format;
                }
                return VK_FORMAT_UNDEFINED;
            }

            // Chooses a depth/stencil format for the requested
            // depth/stencil precision, verifying support on `gpu` instead
            // of assuming it.
            //
            // The Vulkan 1.3 spec only guarantees:
            //   - VK_FORMAT_D16_UNORM is always supported.
            //   - at least one of {VK_FORMAT_X8_D24_UNORM_PACK32,
            //     VK_FORMAT_D32_SFLOAT} is supported.
            //   - at least one of {VK_FORMAT_D24_UNORM_S8_UINT,
            //     VK_FORMAT_D32_SFLOAT_S8_UINT} is supported.
            // Everything else (D16_UNORM_S8_UINT, S8_UINT alone, and
            // *which* member of the two "at least one of" pairs above is
            // actually present) is optional and varies by implementation.
            // Desktop NVIDIA/AMD drivers happen to support all of these,
            // which is why picking a fixed format never showed a problem
            // there -- it isn't guaranteed elsewhere.
            VkFormat getBufferInternalFormat(
                VkPhysicalDevice gpu, OffscreenDepth depth,
                OffscreenStencil stencil)
            {
                const VkFormatFeatureFlags kDSFeature =
                    VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;

                VkFormat out = VK_FORMAT_UNDEFINED;
                switch (depth)
                {
                case OffscreenDepth::kNone:
                    switch (stencil)
                    {
                    case OffscreenStencil::_8:
                        // VK_FORMAT_S8_UINT support is optional and rarely
                        // implemented in practice.  Fall back to a combined
                        // depth/stencil format (the depth aspect is simply
                        // left unused) rather than assuming it exists.
                        out = pickSupportedFormat(
                            gpu,
                            {VK_FORMAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT,
                             VK_FORMAT_D32_SFLOAT_S8_UINT},
                            kDSFeature);
                        break;
                    default:
                        break;
                    }
                    break;
                case OffscreenDepth::_16:
                    switch (stencil)
                    {
                    case OffscreenStencil::_8:
                        // D16_UNORM_S8_UINT is optional; fall back to a
                        // combined format the spec guarantees at least one
                        // of.
                        out = pickSupportedFormat(
                            gpu,
                            {VK_FORMAT_D16_UNORM_S8_UINT,
                             VK_FORMAT_D24_UNORM_S8_UINT,
                             VK_FORMAT_D32_SFLOAT_S8_UINT},
                            kDSFeature);
                        break;
                    default:
                        // VK_FORMAT_D16_UNORM is always supported by the
                        // spec, no query needed.
                        out = VK_FORMAT_D16_UNORM;
                        break;
                    }
                    break;
                case OffscreenDepth::_24:
                    switch (stencil)
                    {
                    case OffscreenStencil::kNone:
                        // There is no pure 24-bit depth format; the closest
                        // equivalent is X8_D24_UNORM_PACK32, with
                        // D32_SFLOAT as the spec-guaranteed alternative.
                        out = pickSupportedFormat(
                            gpu,
                            {VK_FORMAT_X8_D24_UNORM_PACK32,
                             VK_FORMAT_D32_SFLOAT},
                            kDSFeature);
                        break;
                    case OffscreenStencil::_8:
                        // Spec guarantees at least one of these two.
                        out = pickSupportedFormat(
                            gpu,
                            {VK_FORMAT_D24_UNORM_S8_UINT,
                             VK_FORMAT_D32_SFLOAT_S8_UINT},
                            kDSFeature);
                        break;
                    default:
                        break;
                    }
                    break;
                case OffscreenDepth::_32:
                    switch (stencil)
                    {
                    case OffscreenStencil::kNone:
                        out = pickSupportedFormat(
                            gpu,
                            {VK_FORMAT_D32_SFLOAT,
                             VK_FORMAT_X8_D24_UNORM_PACK32},
                            kDSFeature);
                        break;
                    case OffscreenStencil::_8:
                        // Spec guarantees at least one of these two.
                        out = pickSupportedFormat(
                            gpu,
                            {VK_FORMAT_D32_SFLOAT_S8_UINT,
                             VK_FORMAT_D24_UNORM_S8_UINT},
                            kDSFeature);
                        break;
                    default:
                        break;
                    }
                    break;
                default:
                    break;
                }

                if (out == VK_FORMAT_UNDEFINED &&
                    (depth != OffscreenDepth::kNone ||
                     stencil != OffscreenStencil::kNone))
                {
                    throw std::runtime_error(
                        "tl::vlk::OffscreenBuffer: no supported "
                        "depth/stencil format available on this device "
                        "for the requested depth/stencil options.");
                }

                return out;
            }
        } // namespace

        bool OffscreenBufferOptions::operator==(
            const OffscreenBufferOptions& other) const
        {
            return (colorType == other.colorType &&
                    colorFilters == other.colorFilters &&
                    depth == other.depth &&
                    stencil == other.stencil && sampling == other.sampling &&
                    clearColor == other.clearColor &&
                    clearDepth == other.clearDepth &&
                    storeDepth == other.storeDepth &&
                    multiFrameDepth == other.multiFrameDepth &&
                    pbo == other.pbo);
        }

        bool OffscreenBufferOptions::operator!=(
            const OffscreenBufferOptions& other) const
        {
            return !(*this == other);
        }

        namespace
        {
            std::atomic<size_t> objectCount = 0;
            std::atomic<size_t> totalByteCount = 0;
        }

        size_t OffscreenBuffer::getTotalByteCount()
        {
            return totalByteCount;
        }

        size_t OffscreenBuffer::getObjectCount()
        {
            return objectCount;
        }

        static constexpr int NUM_PBO_BUFFERS = 3;

        struct StagingBuffer {
            VkBuffer buffer = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            void* mappedPtr = nullptr;
            VkFence fence = VK_NULL_HANDLE;
        };

        struct OffscreenBuffer::Private
        {
            // Active frame index – must be set by the caller each frame when
            // multiFrameDepth is true.
            uint32_t frameIndex = 0;

            // Number of depth/framebuffer slots actually allocated.
            // 1 when multiFrameDepth == false (original behaviour).
            // ctx.framesInFlight when multiFrameDepth == true.
            uint32_t depthFrameCount = 1;

            math::Size2i size;
            OffscreenBufferOptions options;

            // Ring indices
            int writeIndex = 0;  // where we'll submit the next copy
            int readIndex  = 0;  // where we'll next wait+read

            std::vector<StagingBuffer> pboRing;

            // Vulkan handles
            VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
            VkFormat depthFormat = VK_FORMAT_UNDEFINED;

            // Multisampled color render target (only created when sampling > 1)
            VkImage         msColorImage       = VK_NULL_HANDLE;
            VmaAllocation   msColorAllocation  = VK_NULL_HANDLE;
            VkImageView     msColorImageView   = VK_NULL_HANDLE;
            VkImageLayout   msColorImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;

            // Resolved single-sample color image (public API image/view/layout)
            VkImage         resolveImage       = VK_NULL_HANDLE;
            VmaAllocation   resolveAllocation  = VK_NULL_HANDLE;
            VkImageView     resolveImageView   = VK_NULL_HANDLE;
            VkImageLayout   resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;

            // ----------------------------------------------------------------
            // Per-frame depth resources.
            //   Size == 1  when multiFrameDepth == false  (legacy path).
            //   Size == N  when multiFrameDepth == true   (N = depthFrameCount).
            // All depth accessors index into these vectors with frameIndex.
            // ----------------------------------------------------------------
            std::vector<VkImage>        depthImages;
            std::vector<VmaAllocation>  depthAllocations;
            std::vector<VkImageView>    depthImageViews;
            std::vector<VkImageLayout>  depthLayouts;

            // ----------------------------------------------------------------
            // Per-frame framebuffers – mirrors the depth vector sizing because
            // a VkFramebuffer bakes in a specific depth image view.
            // ----------------------------------------------------------------
            std::vector<VkFramebuffer> framebuffers;

            VkRenderPass clearRenderPass = VK_NULL_HANDLE;
            VkRenderPass loadRenderPass  = VK_NULL_HANDLE;

            VkSampler sampler = VK_NULL_HANDLE;

            VkViewport viewport = {};
            VkRect2D scissor = {};

            bool inRenderPass = false;

            // ----------------------------------------------------------------
            // Helpers to get the active-frame depth handles.
            // ----------------------------------------------------------------
            uint32_t clampedFrameIndex() const
            {
                // Defensive: never go out of bounds even if the caller forgets
                // to call setFrameIndex().
                return (depthFrameCount > 1)
                    ? (frameIndex % depthFrameCount)
                    : 0u;
            }

            VkImage&        activeDepthImage()        { return depthImages[clampedFrameIndex()]; }
            VmaAllocation&  activeDepthAllocation()    { return depthAllocations[clampedFrameIndex()]; }
            VkImageView&    activeDepthImageView()    { return depthImageViews[clampedFrameIndex()]; }
            VkImageLayout&  activeDepthLayout()       { return depthLayouts[clampedFrameIndex()]; }
            VkFramebuffer&  activeFramebuffer()       { return framebuffers[clampedFrameIndex()]; }

            const VkImage&       activeDepthImage()     const { return depthImages[clampedFrameIndex()]; }
            const VkImageView&   activeDepthImageView() const { return depthImageViews[clampedFrameIndex()]; }
            const VkImageLayout& activeDepthLayout()    const { return depthLayouts[clampedFrameIndex()]; }
            const VkFramebuffer& activeFramebuffer()    const { return framebuffers[clampedFrameIndex()]; }
        };

        // ====================================================================
        //  _init
        // ====================================================================

        void OffscreenBuffer::_init(
            const math::Size2i& size, const OffscreenBufferOptions& options)
        {
            TLRENDER_P();

            OffscreenBufferOptions offscreenBufferOptions = options;
            switch(offscreenBufferOptions.colorType)
            {
            case image::PixelType::RGB_U8:
                offscreenBufferOptions.colorType = image::PixelType::RGBA_U8;
                break;
            case image::PixelType::RGB_U16:
                offscreenBufferOptions.colorType = image::PixelType::RGBA_U16;
                break;
            case image::PixelType::RGB_F16:
                offscreenBufferOptions.colorType = image::PixelType::RGBA_F16;
                break;
            case image::PixelType::RGB_F32:
                offscreenBufferOptions.colorType = image::PixelType::RGBA_F32;
                break;
            default:
                break;
            };

            p.size = size;
            p.options = offscreenBufferOptions;
            p.colorFormat = getTextureFormat(p.options.colorType);
            p.depthFormat = getBufferInternalFormat(
                ctx.gpu, p.options.depth, p.options.stencil);

            // Resolve how many depth/framebuffer slots we need.
            if (p.options.multiFrameDepth)
                p.depthFrameCount = vlk::MAX_FRAMES_IN_FLIGHT;
            else
                p.depthFrameCount = 1;

            // Get maximum texture resolution for gfx card
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(ctx.gpu, &props);
            uint32_t maxTextureSize = props.limits.maxImageDimension2D;

            if (p.size.w > maxTextureSize)
                p.size.w = maxTextureSize;
            if (p.size.h > maxTextureSize)
                p.size.h = maxTextureSize;

            // Clamp the requested MSAA sample count to what this device
            // actually supports. VK_SAMPLE_COUNT_8_BIT/16_BIT are optional
            // per the Vulkan 1.3 spec; desktop NVIDIA/AMD GPUs commonly
            // support them, but that isn't guaranteed on every conformant
            // implementation.
            const bool needsDepthStencil =
                p.options.depth != OffscreenDepth::kNone ||
                p.options.stencil != OffscreenStencil::kNone;
            const VkSampleCountFlagBits requestedSamples =
                getVulkanSamples(p.options.sampling);
            const VkSampleCountFlagBits clampedSamples = clampSampleCount(
                props.limits, requestedSamples, needsDepthStencil);
            if (clampedSamples != requestedSamples)
            {
                p.options.sampling = getOffscreenSampling(clampedSamples);
            }

            totalByteCount += vlk::getDataByteCount(VK_IMAGE_TYPE_2D,
                                                    p.size.w,
                                                    p.size.h,
                                                    1,
                                                    p.colorFormat);
            ++objectCount;


            initialize();
        }

        OffscreenBuffer::OffscreenBuffer(Fl_Vk_Context& context) :
            _p(new Private),
            ctx(context)
        {
        }

        OffscreenBuffer::~OffscreenBuffer()
        {
            TLRENDER_P();

            --objectCount;
            totalByteCount -= vlk::getDataByteCount(VK_IMAGE_TYPE_2D,
                                                    p.size.w,
                                                    p.size.h,
                                                    1,
                                                    p.colorFormat);

            cleanup();
        }

        // ====================================================================
        //  cleanup
        // ====================================================================

        void OffscreenBuffer::cleanup()
        {
            TLRENDER_P();

            VkDevice device = ctx.device;

            {
                std::lock_guard mutex(ctx.queue_mutex());
                vkDeviceWaitIdle(device);
            }

            if (p.sampler != VK_NULL_HANDLE)
                vkDestroySampler(device, p.sampler, nullptr);

            // Multisampled color
            if (p.msColorImage != VK_NULL_HANDLE)
                vmaDestroyImage(ctx.allocator, p.msColorImage, p.msColorAllocation);
            p.msColorImage = VK_NULL_HANDLE;
            p.msColorAllocation = VK_NULL_HANDLE;
            if (p.msColorImageView != VK_NULL_HANDLE)
                vkDestroyImageView(device, p.msColorImageView, nullptr);

            // Per-frame framebuffers
            for (auto& fb : p.framebuffers)
            {
                if (fb != VK_NULL_HANDLE)
                    vkDestroyFramebuffer(device, fb, nullptr);
            }
            p.framebuffers.clear();

            if (p.clearRenderPass != VK_NULL_HANDLE)
                vkDestroyRenderPass(device, p.clearRenderPass, nullptr);
            if (p.loadRenderPass != VK_NULL_HANDLE)
                vkDestroyRenderPass(device, p.loadRenderPass, nullptr);

            // Resolved color (always present)
            if (p.resolveImage != VK_NULL_HANDLE)
                vmaDestroyImage(ctx.allocator, p.resolveImage, p.resolveAllocation);
            p.resolveImage = VK_NULL_HANDLE;
            p.resolveAllocation = VK_NULL_HANDLE;
            if (p.resolveImageView != VK_NULL_HANDLE)
                vkDestroyImageView(device, p.resolveImageView, nullptr);

            // Per-frame depth resources
            for (uint32_t i = 0; i < static_cast<uint32_t>(p.depthImageViews.size()); ++i)
            {
                if (p.depthImageViews[i] != VK_NULL_HANDLE)
                    vkDestroyImageView(device, p.depthImageViews[i], nullptr);
                if (p.depthImages[i] != VK_NULL_HANDLE)
                    vmaDestroyImage(ctx.allocator, p.depthImages[i], p.depthAllocations[i]);
            }
            p.depthImages.clear();
            p.depthAllocations.clear();
            p.depthImageViews.clear();
            p.depthLayouts.clear();

            // PBO ring of buffers
            for (auto& pbo : p.pboRing)
            {
                if (pbo.fence != VK_NULL_HANDLE)
                    vkDestroyFence(device, pbo.fence, nullptr);
                if (pbo.buffer != VK_NULL_HANDLE)
                    vmaDestroyBuffer(ctx.allocator, pbo.buffer, pbo.allocation);
            }

            // Reset layouts
            p.msColorImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            p.resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        }

        // ====================================================================
        //  initialize
        // ====================================================================

        void OffscreenBuffer::initialize()
        {
            TLRENDER_P();

            createColorImages();
            createImageViews();

            if (hasDepth() || hasStencil())
            {
                createDepthImages();
                createDepthImageViews();
            }

            // Render passes (shared – they describe the attachment *format*,
            // not which specific image is used, so one set is sufficient).
            createClearRenderPass();
            createLoadRenderPass();

            createFramebuffer();

            if (p.options.pbo)
            {
                createStagingBuffers();
            }
            createSampler();
        }

        // ====================================================================
        //  Frame-index selection
        // ====================================================================

        void OffscreenBuffer::setFrameIndex(uint32_t frameIndex)
        {
            _p->frameIndex = frameIndex;
        }

        uint32_t OffscreenBuffer::getFrameIndex() const
        {
            return _p->frameIndex;
        }

        // ====================================================================
        //  Depth resource creation  (replaces the old single-image helpers)
        // ====================================================================

        void OffscreenBuffer::createDepthImages()
        {
            TLRENDER_P();

            p.depthImages.resize(p.depthFrameCount, VK_NULL_HANDLE);
            p.depthAllocations.resize(p.depthFrameCount, VK_NULL_HANDLE);
            p.depthLayouts.resize(p.depthFrameCount, VK_IMAGE_LAYOUT_UNDEFINED);

            VkSampleCountFlagBits samples = getVulkanSamples(p.options.sampling);

            VkImageCreateInfo imageInfo = {};
            imageInfo.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            imageInfo.imageType     = VK_IMAGE_TYPE_2D;
            imageInfo.extent        = { static_cast<uint32_t>(p.size.w),
                                        static_cast<uint32_t>(p.size.h), 1 };
            imageInfo.mipLevels     = 1;
            imageInfo.arrayLayers   = 1;
            imageInfo.format        = p.depthFormat;
            imageInfo.tiling        = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            imageInfo.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            imageInfo.samples       = samples;
            imageInfo.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;

            VmaAllocationCreateInfo allocCreateInfo{};
            allocCreateInfo.usage         = VMA_MEMORY_USAGE_AUTO;
            allocCreateInfo.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

            for (uint32_t i = 0; i < p.depthFrameCount; ++i)
            {
                if (vmaCreateImage(ctx.allocator, &imageInfo, &allocCreateInfo,
                                   &p.depthImages[i], &p.depthAllocations[i],
                                   nullptr) != VK_SUCCESS)
                    throw std::runtime_error("Failed to create depth image");

#ifndef NDEBUG
                std::string name = string::Format("OffscreenBuffer: depth image {0}").arg(i);
                vmaSetAllocationName(ctx.allocator, p.depthAllocations[i],
                                     name.c_str());
#endif
            }
        }

        void OffscreenBuffer::createDepthImageViews()
        {
            TLRENDER_P();

            p.depthImageViews.resize(p.depthFrameCount, VK_NULL_HANDLE);

            for (uint32_t i = 0; i < p.depthFrameCount; ++i)
            {
                VkImageViewCreateInfo viewInfo = {};
                viewInfo.sType                = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                viewInfo.image                = p.depthImages[i];
                viewInfo.viewType             = VK_IMAGE_VIEW_TYPE_2D;
                viewInfo.format               = p.depthFormat;
                viewInfo.subresourceRange.aspectMask = 0;
                if (hasDepth())
                    viewInfo.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
                if (hasStencil())
                    viewInfo.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
                viewInfo.subresourceRange.levelCount = 1;
                viewInfo.subresourceRange.layerCount = 1;

                if (vkCreateImageView(ctx.device, &viewInfo, nullptr,
                                      &p.depthImageViews[i]) != VK_SUCCESS)
                    throw std::runtime_error("Failed to create depth image view");
            }
        }

        // ====================================================================
        //  Color image creation (unchanged)
        // ====================================================================

        void OffscreenBuffer::createColorImages()
        {
            TLRENDER_P();
            VkDevice device = ctx.device;

            VkSampleCountFlagBits samples = getSampleCount();
            bool multisampled = (samples != VK_SAMPLE_COUNT_1_BIT);

            // --------------------------------------------------
            // 1. Resolve image (always single-sampled)
            // --------------------------------------------------
            {
                VkImageCreateInfo info{};
                info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                info.imageType     = VK_IMAGE_TYPE_2D;
                info.extent        = { static_cast<uint32_t>(p.size.w),
                                       static_cast<uint32_t>(p.size.h), 1 };
                info.mipLevels     = 1;
                info.arrayLayers   = 1;
                info.format        = p.colorFormat;
                info.tiling        = VK_IMAGE_TILING_OPTIMAL;
                info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                info.usage         = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                     VK_IMAGE_USAGE_SAMPLED_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                info.samples       = VK_SAMPLE_COUNT_1_BIT;
                info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;

                VmaAllocationCreateInfo allocCreateInfo{};
                allocCreateInfo.usage         = VMA_MEMORY_USAGE_AUTO;
                allocCreateInfo.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

                if (vmaCreateImage(ctx.allocator, &info, &allocCreateInfo,
                                   &p.resolveImage, &p.resolveAllocation,
                                   nullptr) != VK_SUCCESS)
                    throw std::runtime_error("Failed to create resolve image");
#ifndef NDEBUG
                vmaSetAllocationName(ctx.allocator, p.resolveAllocation,
                                     "OffscreenBuffer: resolve color image" );
#endif
            }

            // --------------------------------------------------
            // 2. Multisampled color image (only when needed)
            // --------------------------------------------------
            if (multisampled)
            {
                VkImageCreateInfo info{};
                info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                info.imageType     = VK_IMAGE_TYPE_2D;
                info.extent        = { static_cast<uint32_t>(p.size.w),
                                       static_cast<uint32_t>(p.size.h), 1 };
                info.mipLevels     = 1;
                info.arrayLayers   = 1;
                info.format        = p.colorFormat;
                info.tiling        = VK_IMAGE_TILING_OPTIMAL;
                info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                info.usage         = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;   // internal only
                info.samples       = samples;
                info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;

                VmaAllocationCreateInfo allocCreateInfo{};
                allocCreateInfo.usage         = VMA_MEMORY_USAGE_AUTO;
                allocCreateInfo.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

                if (vmaCreateImage(ctx.allocator, &info, &allocCreateInfo,
                                   &p.msColorImage, &p.msColorAllocation,
                                   nullptr) != VK_SUCCESS)
                    throw std::runtime_error("Failed to create multisampled color image");

#ifndef NDEBUG
                vmaSetAllocationName(ctx.allocator, p.msColorAllocation,
                                     "OffscreenBuffer: resolve multisampled color image" );
#endif
            }
        }

        std::shared_ptr<OffscreenBuffer> OffscreenBuffer::create(
            Fl_Vk_Context& context, const math::Size2i& size,
            const OffscreenBufferOptions& options)
        {
            auto out =
                std::shared_ptr<OffscreenBuffer>(new OffscreenBuffer(context));
            out->_init(size, options);
            return out;
        }

        // ====================================================================
        //  Simple getters
        // ====================================================================

        const math::Size2i& OffscreenBuffer::getSize() const
        {
            return _p->size;
        }

        int OffscreenBuffer::getWidth() const
        {
            return _p->size.w;
        }

        int OffscreenBuffer::getHeight() const
        {
            return _p->size.h;
        }

        int OffscreenBuffer::getChannelCount() const
        {
            return image::getChannelCount(_p->options.colorType);
        }

        bool OffscreenBuffer::hasDepth() const
        {
            return (_p->options.depth != OffscreenDepth::kNone);
        }

        bool OffscreenBuffer::hasStencil() const
        {
            return (_p->options.stencil != OffscreenStencil::kNone);
        }

        VkSampleCountFlagBits OffscreenBuffer::getSampleCount() const
        {
            return getVulkanSamples(_p->options.sampling);
        }

        const OffscreenBufferOptions& OffscreenBuffer::getOptions() const
        {
            return _p->options;
        }

        VkFormat OffscreenBuffer::getFormat() const
        {
            return _p->colorFormat;
        }

        VkFormat OffscreenBuffer::getDepthFormat() const
        {
            return _p->depthFormat;
        }

        VkImageLayout OffscreenBuffer::getImageLayout() const
        {
            return _p->resolveImageLayout;
        }

        void OffscreenBuffer::setImageLayout(VkImageLayout value)
        {
            _p->resolveImageLayout = value;
        }

        // Depth layout – always operates on the active frame's slot.
        VkImageLayout OffscreenBuffer::getDepthLayout() const
        {
            return _p->activeDepthLayout();
        }

        void OffscreenBuffer::setDepthLayout(VkImageLayout value)
        {
            _p->activeDepthLayout() = value;
        }

        const std::string OffscreenBuffer::getImageLayoutName() const
        {
            return getLayoutName(_p->resolveImageLayout);
        }

        const std::string OffscreenBuffer::getDepthLayoutName() const
        {
            return getLayoutName(_p->activeDepthLayout());
        }

        VkImageView OffscreenBuffer::getImageView() const
        {
            return _p->resolveImageView;
        }

        VkImageView OffscreenBuffer::getDepthImageView() const
        {
            return _p->activeDepthImageView();
        }

        VkImage OffscreenBuffer::getImage() const
        {
            return _p->resolveImage;
        }

        VkImage OffscreenBuffer::getDepthImage() const
        {
            return _p->activeDepthImage();
        }

        VkFramebuffer OffscreenBuffer::getFramebuffer() const
        {
            return _p->activeFramebuffer();
        }

        VkRenderPass OffscreenBuffer::getClearRenderPass() const
        {
            return _p->clearRenderPass;
        }

        VkRenderPass OffscreenBuffer::getLoadRenderPass() const
        {
            return _p->loadRenderPass;
        }

        VkExtent2D OffscreenBuffer::getExtent() const
        {
            return {
                static_cast<uint32_t>(_p->size.w),
                static_cast<uint32_t>(_p->size.h)};
        }

        VkSampler OffscreenBuffer::getSampler() const
        {
            return _p->sampler;
        }

        VkRect2D OffscreenBuffer::getScissor() const
        {
            return _p->scissor;
        }

        VkViewport OffscreenBuffer::getViewport() const
        {
            return _p->viewport;
        }

        // ====================================================================
        //  Image view creation (unchanged)
        // ====================================================================

        void OffscreenBuffer::createImageViews()
        {
            TLRENDER_P();

            VkDevice device = ctx.device;
            bool multisampled = (getSampleCount() != VK_SAMPLE_COUNT_1_BIT);

            // MS color view (only when multisampled)
            if (multisampled)
            {
                VkImageViewCreateInfo viewInfo{};
                viewInfo.sType        = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                viewInfo.image        = p.msColorImage;
                viewInfo.viewType     = VK_IMAGE_VIEW_TYPE_2D;
                viewInfo.format       = p.colorFormat;
                viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                viewInfo.subresourceRange.levelCount = 1;
                viewInfo.subresourceRange.layerCount = 1;

                if (vkCreateImageView(device, &viewInfo, nullptr, &p.msColorImageView) != VK_SUCCESS)
                    throw std::runtime_error("Failed to create MS color image view");
            }

            // Resolve view (always present - this is what the public API returns)
            {
                VkImageViewCreateInfo viewInfo{};
                viewInfo.sType        = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                viewInfo.image        = p.resolveImage;
                viewInfo.viewType     = VK_IMAGE_VIEW_TYPE_2D;
                viewInfo.format       = p.colorFormat;
                viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                viewInfo.subresourceRange.levelCount = 1;
                viewInfo.subresourceRange.layerCount = 1;

                if (vkCreateImageView(device, &viewInfo, nullptr, &p.resolveImageView) != VK_SUCCESS)
                    throw std::runtime_error("Failed to create resolve image view");
            }
        }

        // ====================================================================
        //  Render pass creation (unchanged – describes formats, not images)
        // ====================================================================

        //
        // This function clears all buffers
        //
        void OffscreenBuffer::createClearRenderPass()
        {
            TLRENDER_P();

            VkDevice device = ctx.device;

            VkSampleCountFlagBits samples = getSampleCount();
            bool multisampled = (samples != VK_SAMPLE_COUNT_1_BIT);

            std::vector<VkAttachmentDescription> attachments;

            // MS color (or single-sample if not MS)
            VkAttachmentDescription colorAttachment{};
            colorAttachment.format        = p.colorFormat;
            colorAttachment.samples       = multisampled ? samples : VK_SAMPLE_COUNT_1_BIT;
            colorAttachment.loadOp        = VK_ATTACHMENT_LOAD_OP_CLEAR;
            colorAttachment.storeOp       = multisampled ?
                                            VK_ATTACHMENT_STORE_OP_DONT_CARE :
                                            VK_ATTACHMENT_STORE_OP_STORE;
            colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            colorAttachment.finalLayout   = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachments.push_back(colorAttachment);

            // Resolve attachment
            VkAttachmentDescription resolveAttachment{};
            if (multisampled)
            {
                resolveAttachment.format        = p.colorFormat;
                resolveAttachment.samples       = VK_SAMPLE_COUNT_1_BIT;
                resolveAttachment.loadOp        = VK_ATTACHMENT_LOAD_OP_CLEAR;
                resolveAttachment.storeOp       = VK_ATTACHMENT_STORE_OP_STORE;
                resolveAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                resolveAttachment.finalLayout   = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                attachments.push_back(resolveAttachment);
            }
            else
            {
                colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            }

            // Depth/stencil
            if (hasDepth() || hasStencil())
            {
                VkAttachmentDescription depthAttachment{};
                depthAttachment.format          = p.depthFormat;
                depthAttachment.samples         = multisampled ? samples : VK_SAMPLE_COUNT_1_BIT;
                depthAttachment.loadOp          = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depthAttachment.storeOp         = VK_ATTACHMENT_STORE_OP_STORE;
                depthAttachment.stencilLoadOp   = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depthAttachment.stencilStoreOp  = VK_ATTACHMENT_STORE_OP_STORE;
                depthAttachment.initialLayout   = VK_IMAGE_LAYOUT_UNDEFINED;
                depthAttachment.finalLayout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                attachments.push_back(depthAttachment);
            }

            // Subpass
            VkSubpassDescription subpass{};
            subpass.pipelineBindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount = 1;

            VkAttachmentReference colorRef{};
            colorRef.attachment = 0;
            colorRef.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            subpass.pColorAttachments = &colorRef;

            VkAttachmentReference resolveRef{};
            if (multisampled)
            {
                resolveRef.attachment = 1;
                resolveRef.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                subpass.pResolveAttachments = &resolveRef;
            }

            VkAttachmentReference depthRef{};
            if (hasDepth() || hasStencil())
            {
                depthRef.attachment = multisampled ? 2 : 1;
                depthRef.layout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                subpass.pDepthStencilAttachment = &depthRef;
            }

            VkSubpassDependency deps[2];
            makeOffscreenDependencies(deps, hasDepth() || hasStencil());

            VkRenderPassCreateInfo rpInfo{};
            rpInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rpInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
            rpInfo.pAttachments    = attachments.data();
            rpInfo.dependencyCount = 2;
            rpInfo.pDependencies   = deps;
            rpInfo.subpassCount    = 1;
            rpInfo.pSubpasses      = &subpass;

            if (vkCreateRenderPass(device, &rpInfo, nullptr, &p.clearRenderPass) != VK_SUCCESS)
                throw std::runtime_error("Failed to create clear render pass");
        }


        //
        // This function creates render pass does not clear the color and
        // depth buffers but DOES clear the stencil buffer.
        //
        void OffscreenBuffer::createLoadRenderPass()
        {
            TLRENDER_P();

            VkDevice device = ctx.device;

            VkSampleCountFlagBits samples = getSampleCount();
            bool multisampled = (samples != VK_SAMPLE_COUNT_1_BIT);

            std::vector<VkAttachmentDescription> attachments;

            // MS color
            VkAttachmentDescription colorAttachment{};
            colorAttachment.format        = p.colorFormat;
            colorAttachment.samples       = multisampled ? samples : VK_SAMPLE_COUNT_1_BIT;
            colorAttachment.loadOp        = VK_ATTACHMENT_LOAD_OP_CLEAR; // previous MS data is not preserved
            colorAttachment.storeOp       = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            colorAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colorAttachment.finalLayout   = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachments.push_back(colorAttachment);

            // Resolve
            VkAttachmentDescription resolveAttachment{};
            if (multisampled)
            {
                resolveAttachment.format        = p.colorFormat;
                resolveAttachment.samples       = VK_SAMPLE_COUNT_1_BIT;
                resolveAttachment.loadOp        = VK_ATTACHMENT_LOAD_OP_LOAD; // try to keep previous resolved pixels
                resolveAttachment.storeOp       = VK_ATTACHMENT_STORE_OP_STORE;
                resolveAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                resolveAttachment.finalLayout   = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                attachments.push_back(resolveAttachment);
            }
            else
            {
                // Non-MS case – load previous color
                colorAttachment.loadOp  = VK_ATTACHMENT_LOAD_OP_LOAD;
                colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                attachments[0] = colorAttachment; // update the one we just pushed
            }

            // Depth/stencil (same as original intent)
            if (hasDepth() || hasStencil())
            {
                VkAttachmentDescription depthAttachment{};
                depthAttachment.format         = p.depthFormat;
                depthAttachment.samples        = multisampled ? samples : VK_SAMPLE_COUNT_1_BIT;
                depthAttachment.loadOp         = VK_ATTACHMENT_LOAD_OP_LOAD;
                depthAttachment.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
                depthAttachment.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
                depthAttachment.initialLayout  = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depthAttachment.finalLayout    = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                attachments.push_back(depthAttachment);
            }

            VkSubpassDescription subpass{};
            subpass.pipelineBindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount = 1;

            VkAttachmentReference colorRef{};
            colorRef.attachment = 0;
            colorRef.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            subpass.pColorAttachments = &colorRef;

            VkAttachmentReference resolveRef{};
            if (multisampled)
            {
                resolveRef.attachment = 1;
                resolveRef.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                subpass.pResolveAttachments = &resolveRef;
            }

            VkAttachmentReference depthRef{};
            if (hasDepth() || hasStencil())
            {
                // Fixed: was "multisampled ? 2 : (multisampled ? 2 : 1)" — always evaluates to "multisampled ? 2 : 1"
                depthRef.attachment = multisampled ? 2 : 1;
                depthRef.layout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                subpass.pDepthStencilAttachment = &depthRef;
            }

            VkSubpassDependency deps[2];
            makeOffscreenDependencies(deps, hasDepth() || hasStencil());

            VkRenderPassCreateInfo rpInfo{};
            rpInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rpInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
            rpInfo.pAttachments    = attachments.data();
            rpInfo.dependencyCount = 2;
            rpInfo.pDependencies   = deps;
            rpInfo.subpassCount    = 1;
            rpInfo.pSubpasses      = &subpass;

            if (vkCreateRenderPass(device, &rpInfo, nullptr, &p.loadRenderPass) != VK_SUCCESS)
                throw std::runtime_error("Failed to create load render pass");
        }

        // ====================================================================
        //  Framebuffer creation
        //  One framebuffer per depth frame slot (or one shared when
        //  multiFrameDepth == false).
        // ====================================================================

        void OffscreenBuffer::createFramebuffer()
        {
            TLRENDER_P();
            VkDevice device = ctx.device;

            bool multisampled = (getSampleCount() != VK_SAMPLE_COUNT_1_BIT);
            bool hasDepthOrStencil = hasDepth() || hasStencil();

            p.framebuffers.resize(p.depthFrameCount, VK_NULL_HANDLE);

            for (uint32_t i = 0; i < p.depthFrameCount; ++i)
            {
                std::vector<VkImageView> attachments;

                if (multisampled)
                {
                    attachments.push_back(p.msColorImageView);
                    attachments.push_back(p.resolveImageView);
                }
                else
                {
                    attachments.push_back(p.resolveImageView);
                }

                if (hasDepthOrStencil)
                    attachments.push_back(p.depthImageViews[i]);

                VkFramebufferCreateInfo fbInfo{};
                fbInfo.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
                fbInfo.renderPass      = p.clearRenderPass;
                fbInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
                fbInfo.pAttachments    = attachments.data();
                fbInfo.width           = p.size.w;
                fbInfo.height          = p.size.h;
                fbInfo.layers          = 1;

                if (vkCreateFramebuffer(device, &fbInfo, nullptr,
                                        &p.framebuffers[i]) != VK_SUCCESS)
                    throw std::runtime_error("Failed to create framebuffer");
            }
        }

        // ====================================================================
        //  Memory helpers
        //
        //  No longer used internally now that all allocations go through
        //  ctx.allocator (VMA), which picks memory types itself. Left in
        //  place since it's part of the class's public API declared in the
        //  header; remove it there too if nothing outside this class calls
        //  it.
        // ====================================================================

        uint32_t OffscreenBuffer::findMemoryType(
            uint32_t typeFilter, VkMemoryPropertyFlags properties)
        {
            VkPhysicalDeviceMemoryProperties memProps;
            vkGetPhysicalDeviceMemoryProperties(ctx.gpu, &memProps);

            for (uint32_t i = 0; i < memProps.memoryTypeCount; i++)
            {
                if ((typeFilter & (1 << i)) &&
                    (memProps.memoryTypes[i].propertyFlags & properties) ==
                        properties)
                {
                    return i;
                }
            }
            throw std::runtime_error("Failed to find suitable memory type");
        }

        // ====================================================================
        //  Viewport / scissor (unchanged)
        // ====================================================================

        void OffscreenBuffer::setupViewportAndScissor()
        {
            TLRENDER_P();

            p.viewport = {};
            p.viewport.x = 0.0f;
            // Set the y origin to the bottom of the framebuffer
            p.viewport.y = static_cast<float>(p.size.h);
            p.viewport.width = static_cast<float>(p.size.w);
            // Use a negative height to flip the y-axis
            p.viewport.height = -static_cast<float>(p.size.h);
            p.viewport.minDepth = 0.0f;
            p.viewport.maxDepth = 1.0f;

            p.scissor = {};
            p.scissor.offset = {0, 0};
            p.scissor.extent = {
                static_cast<uint32_t>(p.size.w),
                static_cast<uint32_t>(p.size.h)};
        }

        void OffscreenBuffer::setupScissor(const math::Box2i& value)
        {
            TLRENDER_P();

            if (value.w() > 0 && value.h() > 0)
            {
                p.scissor.offset = { value.x(), value.y() };
                p.scissor.extent = {
                    static_cast<uint32_t>(value.w()),
                    static_cast<uint32_t>(value.h())
                };
            }
        }

        // ====================================================================
        //  Render pass begin/end
        // ====================================================================

        void OffscreenBuffer::beginLoadRenderPass(VkCommandBuffer cmd,
                                                  VkSubpassContents contents)
        {
            TLRENDER_P();

            bool multisampled = (getSampleCount() != VK_SAMPLE_COUNT_1_BIT);

            std::vector<VkClearValue> clearValues;

            // Color attachment (index 0) — never cleared in load pass
            clearValues.push_back({});   // dummy (ignored)

            if (multisampled)
            {
                // Resolve attachment (index 1) — LOAD, so ignored for clear
                clearValues.push_back({});   // dummy
            }

            if (hasDepth() || hasStencil())
            {
                // Depth/stencil (index 2 when MS, index 1 when not) — stencil is cleared
                VkClearValue depthClear = {};
                depthClear.depthStencil = {1.0f, 0};
                clearValues.push_back(depthClear);
            }

            VkRenderPassBeginInfo beginInfo = {};
            beginInfo.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            beginInfo.renderPass        = p.loadRenderPass;
            beginInfo.framebuffer       = p.activeFramebuffer();   // ← active frame
            beginInfo.renderArea.offset = {0, 0};
            beginInfo.renderArea.extent = getExtent();
            beginInfo.clearValueCount   = static_cast<uint32_t>(clearValues.size());
            beginInfo.pClearValues      = clearValues.data();

            vkCmdBeginRenderPass(cmd, &beginInfo, contents);

            setupViewportAndScissor(cmd);
        }

        void OffscreenBuffer::beginClearRenderPass(VkCommandBuffer cmd,
                                                   VkSubpassContents contents)
        {
            TLRENDER_P();

            bool multisampled = (getSampleCount() != VK_SAMPLE_COUNT_1_BIT);

            std::vector<VkClearValue> clearValues;

            // Color clear (always for attachment 0)
            VkClearValue colorClear = {};
            const image::Color4f& color = p.options.clearColor;
            colorClear.color = {{color.r, color.g, color.b, color.a}};
            clearValues.push_back(colorClear);

            if (multisampled)
            {
                // Resolve attachment (index 1) uses DONT_CARE → value ignored, but slot required
                clearValues.push_back({});  // dummy
            }

            if (hasDepth() || hasStencil())
            {
                // Depth/stencil clear (attachment index 2 when MS, or 1 when not)
                VkClearValue depthClear = {};
                depthClear.depthStencil = {1.0f, 0};   // depth=1.0, stencil=0
                clearValues.push_back(depthClear);
            }

            VkRenderPassBeginInfo beginInfo = {};
            beginInfo.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            beginInfo.renderPass        = p.clearRenderPass;
            beginInfo.framebuffer       = p.activeFramebuffer();   // ← active frame
            beginInfo.renderArea.offset = {0, 0};
            beginInfo.renderArea.extent = getExtent();
            beginInfo.clearValueCount   = static_cast<uint32_t>(clearValues.size());
            beginInfo.pClearValues      = clearValues.data();

            vkCmdBeginRenderPass(cmd, &beginInfo, contents);

            setupViewportAndScissor(cmd);
        }

        void OffscreenBuffer::setupViewportAndScissor(VkCommandBuffer cmd)
        {
            TLRENDER_P();

            setupViewportAndScissor();

            vkCmdSetViewport(cmd, 0, 1, &p.viewport);
            vkCmdSetScissor(cmd, 0, 1, &p.scissor);
        }

        void OffscreenBuffer::transitionToColorAttachment(VkCommandBuffer cmd)
        {
            TLRENDER_P();
            bool multisampled = (getSampleCount() != VK_SAMPLE_COUNT_1_BIT);

            // MS color (if present)
            if (multisampled && p.msColorImageLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                transitionImageLayout(cmd, p.msColorImage, p.msColorImageLayout,
                                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                p.msColorImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }

            // Resolve color (always)
            if (p.resolveImageLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            {
                transitionImageLayout(cmd, p.resolveImage, p.resolveImageLayout,
                                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                p.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
        }

        // Now correct.
        void OffscreenBuffer::barrierDepthForAttachment(VkCommandBuffer cmd)
        {
            TLRENDER_P();

            VkImage depthImage = p.activeDepthImage();
            VkImageLayout& currentLayout = p.activeDepthLayout();

            // Ensure we are in the correct layout for an attachment
            // If it's already READ_ONLY from a previous transition, we MUST move it back.
            VkImageLayout oldLayout = currentLayout;
            VkImageLayout newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

            VkImageMemoryBarrier barrier{};
            barrier.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.oldLayout     = oldLayout;
            barrier.newLayout     = newLayout;

            // SOURCE: Wait for the previous pass to finish writing depth.
            barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

            // DESTINATION: Allow the next pass to read the depth attachment.
            barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

            barrier.image         = depthImage;
            barrier.subresourceRange.aspectMask = 0;
            if (hasDepth())
                barrier.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
            if (hasStencil())
                barrier.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;

            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.subresourceRange.baseMipLevel   = 0;
            barrier.subresourceRange.levelCount     = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount     = 1;

            // We synchronize between the end of the previous depth tests and the start of the next ones.

            vkCmdPipelineBarrier(
                cmd,
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // src stages
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,                                            // dst stage (depth test)
                0,                                                                                     // dependency flags
                0, nullptr, 0, nullptr,
                1, &barrier
                );

            currentLayout = newLayout;
        }

        void OffscreenBuffer::transitionToShaderRead(VkCommandBuffer cmd)
        {
            TLRENDER_P();

            if (p.resolveImageLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                return;

            transitionImageLayout(cmd, p.resolveImage, p.resolveImageLayout,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            p.resolveImageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        void OffscreenBuffer::endRenderPass(VkCommandBuffer cmd)
        {
            TLRENDER_P();
            vkCmdEndRenderPass(cmd);

            bool multisampled = (getSampleCount() != VK_SAMPLE_COUNT_1_BIT);
            if (multisampled)
                p.msColorImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            p.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            if (hasDepth() || hasStencil())
                p.activeDepthLayout() = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        }

        // ====================================================================
        //  Depth transitions – always operate on the active frame's depth image
        // ====================================================================
        void OffscreenBuffer::transitionDepthToStencilAttachment(VkCommandBuffer cmd)
        {
            TLRENDER_P();

            VkImage        depthImage    = p.activeDepthImage();
            VkImageLayout& currentLayout = p.activeDepthLayout();

            VkImageLayout oldLayout = currentLayout;
            VkImageLayout newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

            // Always issue a barrier (even if layout is already correct).
            // This is the critical synchronization point between the opaque render pass
            // and the OIT render pass.
            VkImageMemoryBarrier barrier{};
            barrier.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.oldLayout     = oldLayout;
            barrier.newLayout     = newLayout;
            barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            barrier.image         = depthImage;

            barrier.subresourceRange.aspectMask = 0;
            if (hasDepth())  barrier.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
            if (hasStencil()) barrier.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
            barrier.subresourceRange.baseMipLevel   = 0;
            barrier.subresourceRange.levelCount     = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount     = 1;

            vkCmdPipelineBarrier(
                cmd,
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,  // previous pass
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // OIT
                0,
                0, nullptr,
                0, nullptr,
                1, &barrier);

            currentLayout = newLayout;  // keep tracking happy
        }

        void OffscreenBuffer::transitionDepthToShaderRead(VkCommandBuffer cmd)
        {
            TLRENDER_P();

            VkImageLayout& currentLayout = p.activeDepthLayout();
            VkImage        depthImage    = p.activeDepthImage();

            VkImageLayout newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

            if (currentLayout == newLayout)
                return;

            VkImageMemoryBarrier barrier{};
            barrier.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.oldLayout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            barrier.newLayout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.image         = depthImage;

            barrier.subresourceRange.aspectMask = 0;
            if (hasDepth())
                barrier.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
            if (hasStencil())
                barrier.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
            barrier.subresourceRange.baseMipLevel   = 0;
            barrier.subresourceRange.levelCount     = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount     = 1;

            vkCmdPipelineBarrier(
                cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                nullptr, 1, &barrier);

            currentLayout = newLayout;
        }

        // ====================================================================
        //  Sampler (unchanged)
        // ====================================================================

        void OffscreenBuffer::createSampler()
        {
            TLRENDER_P();

            VkSamplerCreateInfo samplerInfo = {};
            samplerInfo.sType            = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            samplerInfo.magFilter        = getTextureFilter(p.options.colorFilters.magnify);
            samplerInfo.minFilter        = getTextureFilter(p.options.colorFilters.minify);
            samplerInfo.addressModeU     = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.addressModeV     = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.addressModeW     = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.anisotropyEnable = VK_FALSE;
            samplerInfo.borderColor      = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
            samplerInfo.unnormalizedCoordinates = VK_FALSE;
            samplerInfo.compareEnable    = VK_FALSE;
            samplerInfo.mipmapMode       = VK_SAMPLER_MIPMAP_MODE_LINEAR;

            if (vkCreateSampler(ctx.device, &samplerInfo, nullptr, &p.sampler) != VK_SUCCESS)
            {
                throw std::runtime_error(
                    "Failed to create sampler for offscreen buffer.");
            }
        }

        // ====================================================================
        //  PBO / staging buffers (unchanged)
        // ====================================================================

        void OffscreenBuffer::createStagingBuffers()
        {
            TLRENDER_P();

            // Calculate bufferSize
            image::Info info(p.size.w, p.size.h, p.options.colorType);
            VkDeviceSize bufferSize = image::getDataByteCount(info);

            VkDevice device = ctx.device;

            // Create Staging buffers
            p.pboRing.resize(NUM_PBO_BUFFERS);
            for (int i = 0; i < NUM_PBO_BUFFERS; ++i)
            {
                auto& pbo = p.pboRing[i];

                VkBufferCreateInfo bufferInfo = {};
                bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                bufferInfo.size        = bufferSize;
                bufferInfo.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

                //
                // Important:  we must use VK_MEMORY_PROPERTY_HOST_CACHED_BIT
                //             for fast readbacks and invalidate the memory
                //             before accessing the pointer.  HOST_ACCESS_RANDOM
                //             is the VMA hint that steers it toward cached
                //             host memory for readback (as opposed to
                //             SEQUENTIAL_WRITE, which is meant for uploads).
                //
                VmaAllocationCreateInfo allocCreateInfo{};
                allocCreateInfo.usage         = VMA_MEMORY_USAGE_AUTO;
                allocCreateInfo.flags         =
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
                allocCreateInfo.requiredFlags =
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

                VmaAllocationInfo allocationInfo{};
                if (vmaCreateBuffer(ctx.allocator, &bufferInfo, &allocCreateInfo,
                                    &pbo.buffer, &pbo.allocation,
                                    &allocationInfo) != VK_SUCCESS)
                    throw std::runtime_error("Failed to create staging buffer");

                // VMA_ALLOCATION_CREATE_MAPPED_BIT gives us a persistent
                // pointer for the lifetime of the allocation.
                pbo.mappedPtr = allocationInfo.pMappedData;

                VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
                fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT; // allow reuse on first frame
                vkCreateFence(device, &fenceInfo, nullptr, &pbo.fence);
            }
        }

        void OffscreenBuffer::readPixels(VkCommandBuffer cmd,
                                         int32_t x, int32_t y,
                                         uint32_t w, uint32_t h)
        {
            TLRENDER_P();

            VkDevice device = ctx.device;

            auto& pbo = p.pboRing[p.writeIndex];
            VkResult result = vkWaitForFences(device, 1, &pbo.fence, VK_TRUE,
                                              UINT64_MAX);
            if (result != VK_SUCCESS) {
                fprintf(stderr, "OffscreenBuffer: vkWaitForFences failed: %s\n", string_VkResult(result));
                return;
            }
            vkResetFences(device, 1, &pbo.fence);

            // Transition image to TRANSFER_SRC
            transitionImageLayout(cmd, p.resolveImage,
                                  p.resolveImageLayout,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

            // Setup copy region
            VkBufferImageCopy region{};
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel = 0;
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount = 1;
            region.imageOffset = {x, y, 0};

            if (w == 0) w = p.size.w;
            if (h == 0) h = p.size.h;

            region.imageExtent = {w, h, 1};

            vkCmdCopyImageToBuffer(cmd, p.resolveImage,
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   pbo.buffer, 1, &region);

            // Transition back if needed
            transitionImageLayout(cmd, p.resolveImage,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

            p.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }

        void OffscreenBuffer::submitReadback(VkCommandBuffer cmd)
        {
            TLRENDER_P();

            VkResult result;
            VkDevice device = ctx.device;

            VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submitInfo.commandBufferCount = 1;
            submitInfo.pCommandBuffers = &cmd;

            {
                std::lock_guard<std::mutex> lock(ctx.queue_mutex());
                result = vkQueueSubmit(ctx.queue(), 1, &submitInfo,
                                       p.pboRing[p.writeIndex].fence);
            }

            if (result != VK_SUCCESS)
            {
                fprintf(stderr,
                        "OffscreenBuffer::vkQueueSubmit failed: %s\n",
                        string_VkResult(result));
                return;
            }

            p.writeIndex = (p.writeIndex + 1) % NUM_PBO_BUFFERS;
        }

        void OffscreenBuffer::readPixelsInline(VkCommandBuffer cmd,
                                               int32_t x, int32_t y,
                                               uint32_t w, uint32_t h)
        {
            TLRENDER_P();

            // No fence management here — completion is tracked externally
            // via FLTK's frame fence (see usd_window::flush()).
            // The ring still protects against overwriting a slot too quickly
            // because flush() waits synchronously each frame.
            auto& pbo = p.pboRing[p.writeIndex];

            VkBufferImageCopy region{};
            region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel       = 0;
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount     = 1;
            region.imageOffset = {x, y, 0};
            if (w == 0) w = p.size.w;
            if (h == 0) h = p.size.h;
            region.imageExtent = {w, h, 1};

            transitionImageLayout(cmd, p.resolveImage,
                                  p.resolveImageLayout,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

            vkCmdCopyImageToBuffer(cmd, p.resolveImage,
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   pbo.buffer, 1, &region);

            // Transition back so the image is ready as a shader source next
            transitionImageLayout(cmd, p.resolveImage,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            p.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            // Advance ring — the data will be in the slot we just recorded into
            p.writeIndex = (p.writeIndex + 1) % NUM_PBO_BUFFERS;
        }

        void* OffscreenBuffer::getInlineReadbackPtr()
        {
            TLRENDER_P();

            // The last-written slot is one behind the current writeIndex
            int slot = (p.writeIndex - 1 + NUM_PBO_BUFFERS) % NUM_PBO_BUFFERS;
            auto& pbo = p.pboRing[slot];

            // Invalidate host cache so we see the GPU's writes
            vmaInvalidateAllocation(ctx.allocator, pbo.allocation, 0, VK_WHOLE_SIZE);

            return pbo.mappedPtr;
        }

        VkResult OffscreenBuffer::getLatestReadPixels(void*& imageData)
        {
            TLRENDER_P();

            VkDevice device = ctx.device;
            auto& pbo = p.pboRing[p.readIndex];

            // Check fence result without waiting indefinitely
            VkResult result = vkGetFenceStatus(device, pbo.fence);

            if (result == VK_SUCCESS)
            {
                // Invalidate host cache so we see the GPU's writes
                vmaInvalidateAllocation(ctx.allocator, pbo.allocation, 0, VK_WHOLE_SIZE);

                imageData = pbo.mappedPtr;

                p.readIndex = (p.readIndex + 1) % NUM_PBO_BUFFERS;

                return VK_SUCCESS;
            }
            else
            {
                return result;
            }
        }

        // ====================================================================
        //  doCreate
        // ====================================================================

        bool doCreate(
            const std::shared_ptr<OffscreenBuffer>& offscreenBuffer,
            const math::Size2i& size, const OffscreenBufferOptions& options)
        {
            bool out = false;
            out |= size.isValid() && !offscreenBuffer;
            out |= size.isValid() && offscreenBuffer &&
                   offscreenBuffer->getSize() != size;
            out |= offscreenBuffer && offscreenBuffer->getOptions() != options;
            return out;
        }
    } // namespace vlk
} // namespace tl
