// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include "mrvCore/mrvBackend.h"

#ifdef VULKAN_BACKEND

#include "mrvWidgets/mrvWaveform.h"
#include "mrvWidgets/mrvWaveformShaders.h"
#include "mrvWidgets/mrViewer.h"

#include "mrvCore/mrvColor.h"
#include "mrvCore/mrvColorSpaces.h"
#include "mrvOS/mrvI8N.h"

#include <tlCore/Image.h>
#include <tlCore/Math.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace mrv
{
    namespace
    {
        constexpr int      kMinWidth = 250;
        constexpr uint32_t kGroupSize = 128; // as in the compute shader

        //! Layouts shared with the shaders.
        struct ComputePush
        {
            int32_t  width, height;
            uint32_t count;
            int32_t  mode, hdr, logScale;
            float    maxValue;
            int32_t  transfer;
        };

        struct DrawPush
        {
            float   offset[2];
            float   scale[2];
            int32_t width, height;
        };
    } // namespace

    struct Waveform::Private
    {
        ViewerUI*    ui = nullptr;
        WaveformMode mode = WaveformMode::Monochrome;
        bool         hdrMode = true;
        float        hdrMaxValue = 12.f;
        bool         hdrLogScale = true;

        std::vector<float> samples; // RGB and horizontal position
        int                sampledWidth = 0;
        uint64_t           generation = 1;

        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        VkDescriptorPool      pool = VK_NULL_HANDLE;
        VkDescriptorSet       sets[VkScope::kMaxFrames] = {};
        VkPipelineLayout      computeLayout = VK_NULL_HANDLE;
        VkPipelineLayout      drawLayout = VK_NULL_HANDLE;
        VkPipeline            computePipeline = VK_NULL_HANDLE;
        VkPipeline            drawPipeline = VK_NULL_HANDLE;
        ScopeBuffer           sampleBuffers[VkScope::kMaxFrames];
        ScopeBuffer           binBuffers[VkScope::kMaxFrames];
        bool                  binned = false;

        std::vector<ScopeVertex> vertices;

        //! How the shader must linearize the pixels of the main viewport.
        int transfer() const
        {
            if (!hdrMode || ui->uiPixelWindow->uiPixelValue->value() ==
                                PixelValue::kOriginal)
                return 0;
            const auto space = ui->uiView->getContext().colorSpace;
            if (space == VK_COLOR_SPACE_HDR10_ST2084_EXT)
                return 1;
            if (space == VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT)
                return 2;
            return 0;
        }

        void buildGrid(int width, int height)
        {
            vertices.clear();

            // A dashed line for a value, where 0 is the bottom, 1 the top.
            auto dashed = [&](float norm, int r, int g, int b)
            {
                const float py =
                    height - 1 - static_cast<int>(norm * (height - 1)) + .5f;
                // addLine() extends each end by half a unit, so this lights
                // three units and leaves one dark, like FL_DASH.
                for (int X = 0; X < width; X += 4)
                    addLine(vertices, X + .5f, py, X + 2.5f, py, r, g, b);
            };
            auto toNorm = [&](float v)
            {
                const float n =
                    hdrLogScale
                        ? std::log2(v + 1.f) / std::log2(hdrMaxValue + 1.f)
                        : v / hdrMaxValue;
                return math::clamp(n, 0.f, 1.f);
            };

            if (!hdrMode)
            {
                dashed(0.f, 80, 80, 80);
                dashed(1.f, 200, 200, 200);
            }
            else
            {
                dashed(toNorm(1.f), 220, 180, 50); // SDR white point
                for (float stops = 2.f; stops <= hdrMaxValue; stops *= 2.f)
                    dashed(toNorm(stops), 100, 100, 100);
                dashed(1.f, 200, 200, 200); // HDR ceiling
            }

            if (mode == WaveformMode::Parade)
            {
                for (int i = 1; i < 3; ++i)
                {
                    const float px = i * (width / 3) + .5f;
                    addLine(vertices, px, 0, px, height, 90, 90, 90);
                }
            }
        }
    };

    // ── Widget ───────────────────────────────────────────────────────────
    Waveform::Waveform(int X, int Y, int W, int H, const char* L) :
        VkScope(X, Y, W, H, L),
        _p(new Private)
    {
        color(FL_BLACK);
        tooltip(_("Mark an area in the image with SHIFT + the left mouse "
                  "button"));
    }

    Waveform::~Waveform()
    {
        closeView();
    }

    void Waveform::main(ViewerUI* m)
    {
        _p->ui = m;
    }

    void Waveform::setMode(WaveformMode mode)
    {
        _p->mode = mode;
        redrawView();
    }

    void Waveform::setHDRMode(bool enabled)
    {
        _p->hdrMode = enabled;
        redrawView();
    }

    bool  Waveform::isHDRMode()     const { return _p->hdrMode;     }
    float Waveform::hdrMaxValue()   const { return _p->hdrMaxValue; }
    bool  Waveform::isHDRLogScale() const { return _p->hdrLogScale; }

    void Waveform::setHDRMaxValue(float value)
    {
        _p->hdrMaxValue = value;
        redrawView();
    }

    void Waveform::setHDRLogScale(bool value)
    {
        _p->hdrLogScale = value;
        redrawView();
    }

    void Waveform::resize(int X, int Y, int W, int H)
    {
        TLRENDER_P();

        W = std::max(W, kMinWidth);
        VkScope::resize(X, Y, W, W / 2);

        // The samples depend on the width.  Have the viewport draw again, so
        // that it calls update() with its current pixels.
        if (p.sampledWidth > 0 && p.sampledWidth != w())
            p.ui->uiView->redraw();
    }

    //! The viewport's pixels are only valid during this call, so sample them
    //! here and keep no pointer to them.
    void Waveform::update(const area::Info& info)
    {
        TLRENDER_P();

        const uint8_t* image =
            reinterpret_cast<const uint8_t*>(p.ui->uiView->image());
        p.sampledWidth = w();
        ++p.generation;
        p.samples.clear();

        if (image && info.box.isValid())
        {
            const int stepX =
                std::max(1, (info.box.max.x - info.box.min.x) / w());
            const int stepY =
                std::max(1, (info.box.max.y - info.box.min.y) / w());
            const size_t pixelSize =
                image::getChannelCount(info.pixelType) *
                (image::getBitDepth(info.pixelType) / 8);
            const size_t W = info.box.w();
            const size_t H = info.box.h();

            p.samples.reserve((W / stepX + 1) * (H / stepY + 1) * 4);
            for (size_t X = 0; X < W; X += stepX)
            {
                const float pct = static_cast<float>(X) / W;
                for (size_t Y = 0; Y < H; Y += stepY)
                {
                    const image::Color4f c = color::fromVoidPtr(
                        image + (X + Y * W) * pixelSize, info.pixelType);
                    p.samples.insert(p.samples.end(), {c.r, c.g, c.b, pct});
                }
            }
        }

        redrawView();
    }

    // ── Vulkan ───────────────────────────────────────────────────────────
    void Waveform::createResources()
    {
        TLRENDER_P();

        VkDescriptorSetLayoutBinding bindings[2] = {};
        for (uint32_t i = 0; i < 2; ++i)
        {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        bindings[1].stageFlags |= VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo layoutInfo = {};
        layoutInfo.sType =
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = 2;
        layoutInfo.pBindings = bindings;

        const VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                           2 * kMaxFrames};
        VkDescriptorPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.maxSets = kMaxFrames;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;

        if (vkCreateDescriptorSetLayout(vkDevice(), &layoutInfo, nullptr,
                                        &p.setLayout) != VK_SUCCESS ||
            vkCreateDescriptorPool(vkDevice(), &poolInfo, nullptr, &p.pool) !=
                VK_SUCCESS)
            throw std::runtime_error("Waveform descriptors");

        VkDescriptorSetLayout layouts[kMaxFrames];
        std::fill(layouts, layouts + kMaxFrames, p.setLayout);
        VkDescriptorSetAllocateInfo alloc = {};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = p.pool;
        alloc.descriptorSetCount = kMaxFrames;
        alloc.pSetLayouts = layouts;
        if (vkAllocateDescriptorSets(vkDevice(), &alloc, p.sets) != VK_SUCCESS)
            throw std::runtime_error("Waveform descriptor sets");

        p.computeLayout = createLayout(
            VK_SHADER_STAGE_COMPUTE_BIT, sizeof(ComputePush), p.setLayout);
        p.drawLayout = createLayout(
            VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(DrawPush), p.setLayout);

        VkComputePipelineCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        info.stage.sType =
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = createShader(
            waveformBinCompute_spv, sizeof(waveformBinCompute_spv));
        info.stage.pName = "main";
        info.layout = p.computeLayout;
        const VkResult result = vkCreateComputePipelines(
            vkDevice(), window_vk().pipelineCache(), 1, &info, nullptr,
            &p.computePipeline);
        vkDestroyShaderModule(vkDevice(), info.stage.module, nullptr);
        if (result != VK_SUCCESS)
            throw std::runtime_error("Waveform compute pipeline");

        VkPipelineVertexInputStateCreateInfo vi = {};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        p.drawPipeline = createPipeline(
            p.drawLayout, waveformVertex_spv, sizeof(waveformVertex_spv),
            waveformFragment_spv, sizeof(waveformFragment_spv), vi,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    }

    void Waveform::destroyResources()
    {
        TLRENDER_P();
        const VkDevice device = vkDevice();

        vkDestroyPipeline(device, p.computePipeline, nullptr);
        vkDestroyPipeline(device, p.drawPipeline, nullptr);
        vkDestroyPipelineLayout(device, p.computeLayout, nullptr);
        vkDestroyPipelineLayout(device, p.drawLayout, nullptr);
        vkDestroyDescriptorPool(device, p.pool, nullptr); // frees the sets
        vkDestroyDescriptorSetLayout(device, p.setLayout, nullptr);
        p.computePipeline = p.drawPipeline = VK_NULL_HANDLE;
        p.computeLayout = p.drawLayout = VK_NULL_HANDLE;
        p.pool = VK_NULL_HANDLE;
        p.setLayout = VK_NULL_HANDLE;
        for (int i = 0; i < kMaxFrames; ++i)
        {
            p.sampleBuffers[i].destroy(device);
            p.binBuffers[i].destroy(device);
        }
    }

    void Waveform::compute(VkCommandBuffer cmd, int frame)
    {
        TLRENDER_P();

        p.binned = false;
        const VkDeviceSize sampleBytes = p.samples.size() * sizeof(float);
        const VkDeviceSize binBytes =
            static_cast<VkDeviceSize>(w()) * h() * 6 * sizeof(uint32_t);
        ScopeBuffer& samples = p.sampleBuffers[frame];
        ScopeBuffer& bins = p.binBuffers[frame];
        if (sampleBytes == 0 ||
            !samples.reserve(vkGpu(), vkDevice(), sampleBytes,
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
            !bins.reserve(vkGpu(), vkDevice(), binBytes,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                          false))
            return;

        // The samples are only uploaded when they change.
        if (samples.generation != p.generation)
        {
            std::memcpy(samples.mapped, p.samples.data(), sampleBytes);
            samples.generation = p.generation;
        }

        // This frame's set is idle, as its fence has been waited on.
        const VkDescriptorBufferInfo buffers[2] = {
            {samples.buffer, 0, sampleBytes}, {bins.buffer, 0, binBytes}};
        VkWriteDescriptorSet writes[2] = {};
        for (uint32_t i = 0; i < 2; ++i)
        {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = p.sets[frame];
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &buffers[i];
        }
        vkUpdateDescriptorSets(vkDevice(), 2, writes, 0, nullptr);

        VkMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;

        vkCmdFillBuffer(cmd, bins.buffer, 0, binBytes, 0);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask =
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(
            cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, nullptr,
            0, nullptr);

        ComputePush push = {};
        push.width = w();
        push.height = h();
        push.count = static_cast<uint32_t>(p.samples.size() / 4);
        push.mode = static_cast<int32_t>(p.mode);
        push.hdr = p.hdrMode;
        push.logScale = p.hdrLogScale;
        push.maxValue = p.hdrMaxValue;
        push.transfer = p.transfer();

        vkCmdBindPipeline(
            cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.computePipeline);
        vkCmdBindDescriptorSets(
            cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.computeLayout, 0, 1,
            &p.sets[frame], 0, nullptr);
        vkCmdPushConstants(cmd, p.computeLayout, VK_SHADER_STAGE_COMPUTE_BIT,
                           0, sizeof(push), &push);
        vkCmdDispatch(cmd, (push.count + kGroupSize - 1) / kGroupSize, 1, 1);

        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(
            cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &barrier, 0, nullptr,
            0, nullptr);
        p.binned = true;
    }

    void Waveform::render(VkCommandBuffer cmd, int frame)
    {
        TLRENDER_P();

        if (p.binned)
        {
            Fl_Vk_Window& view = window_vk();
            DrawPush push = {};
            push.offset[0] = offsetX();
            push.offset[1] = offsetY();
            push.scale[0] = static_cast<float>(view.pixel_w()) / view.w();
            push.scale[1] = static_cast<float>(view.pixel_h()) / view.h();
            push.width = w();
            push.height = h();

            vkCmdBindPipeline(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.drawPipeline);
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.drawLayout, 0, 1,
                &p.sets[frame], 0, nullptr);
            vkCmdPushConstants(cmd, p.drawLayout,
                               VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                               &push);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        }

        p.buildGrid(w(), h());
        drawLines(cmd, frame, p.vertices);
    }

} // namespace mrv

#endif // VULKAN_BACKEND
