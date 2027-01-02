// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include "mrvCore/mrvBackend.h"

#ifdef VULKAN_BACKEND

#include "mrvWidgets/mrvVectorscope.h"
#include "mrvWidgets/mrvVectorscopeShaders.h"
#include "mrvWidgets/mrViewer.h"

#include "mrvCore/mrvColor.h"
#include "mrvCore/mrvColorSpaces.h"
#include "mrvOS/mrvI8N.h"

#include <tlCore/Image.h>
#include <tlCore/Math.h>


#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace mrv
{
    namespace
    {
        constexpr int   kMinDiameter = 250;
        constexpr float kScale = 0.85f;

        //! Layout shared with the shaders.
        struct Push
        {
            float   offset[2];
            float   viewSize[2];
            float   diameter;
            float   chromaNorm;
            float   invRefWhite;
            int32_t method;
            int32_t transfer;
        };

        struct ColorTarget
        {
            char    name;
            float   r, g, b;
            uint8_t labelR, labelG, labelB;
        };

        constexpr ColorTarget kColorTargets[6] = {
            {'R', 1.f, 0.f, 0.f, 255, 80, 80},
            {'Y', 1.f, 1.f, 0.f, 255, 255, 80},
            {'G', 0.f, 1.f, 0.f, 80, 255, 80},
            {'C', 0.f, 1.f, 1.f, 80, 255, 255},
            {'B', 0.f, 0.f, 1.f, 80, 80, 255},
            {'M', 1.f, 0.f, 1.f, 255, 80, 255},
        };

        void toCbCr(float r, float g, float b, VectorscopeMethod method,
                    float& cb, float& cr)
        {
            const image::Color4f in(r, g, b);
            const image::Color4f out =
                method == VectorscopeMethod::ITU601
                    ? color::rgb::to_ITU601(in)
                    : method == VectorscopeMethod::ITU709
                          ? color::rgb::to_ITU709(in)
                          : color::rgb::to_Rec2020(in);
            cb = out.g;
            cr = out.b;
        }

        float maxChromaRadius(VectorscopeMethod method)
        {
            float out = 0.f;
            for (const auto& t : kColorTargets)
            {
                float cb, cr;
                toCbCr(t.r, t.g, t.b, method, cb, cr);
                out = std::max(out, std::sqrt(cb * cb + cr * cr));
            }
            return out;
        }

        //! Each group of four digits is a stroke x0 y0 x1 y1 on a 4x6 grid.
        const char* glyph(char c)
        {
            switch (c)
            {
            case 'R': return "0006 0030 3041 4142 4233 3303 2346";
            case 'Y': return "0023 4023 2326";
            case 'G': return "4130 3010 1001 0105 0516 1636 3645 4543 4323";
            case 'C': return "4130 3010 1001 0105 0516 1636 3645";
            case 'B': return "0006 0030 3041 4142 4233 3303 3344 4445 4536 3606";
            case 'M': return "0600 0023 2340 4046";
            case 'T': return "0040 2026";
            case 'b': return "0006 0333 3344 4445 4536 3606";
            case 'r': return "1216 1422 2232 3243";
            case '+': return "0343 2125";
            case '-': return "0343";
            case '.': return "1526";
            case '0': return "1030 3041 4145 4536 3616 1605 0501 0110";
            case '1': return "1120 2026 1636";
            case '2': return "0110 1030 3041 4142 4206 0646";
            case '6': return "3010 1001 0105 0516 1636 3645 4544 4433 3303";
            case '7': return "0040 4016";
            case '9': return "4313 1302 0201 0110 1030 3041 4145 4536 3616";
            default: return "";
            }
        }

        //! (x, y) is the left end of the baseline, as with fl_draw.
        void addText(std::vector<ScopeVertex>& out, const char* text, float x,
                     float y, float size, int r, int g, int b,
                     float width = 1.f)
        {
            const float s = size / 9.f;
            for (; *text; ++text, x += 5.5f * s)
            {
                for (const char* q = glyph(*text); *q;)
                {
                    if (*q == ' ')
                    {
                        ++q;
                        continue;
                    }
                    addLine(out, x + (q[0] - '0') * s,
                            y + (q[1] - '6') * s, x + (q[2] - '0') * s,
                            y + (q[3] - '6') * s, r, g, b, width);
                    q += 4;
                }
            }
        }

        void buildGrid(std::vector<ScopeVertex>& out, int diameter,
                       VectorscopeMethod method, float chromaNorm)
        {
            out.clear();
            const float R = diameter / 2.f;
            const float c = diameter / 2 + .5f;
            const float boxSz = std::max(12, diameter / 30);

            const int segments = 128;
            const float radius = R - .5f;
            for (int i = 0; i < segments; ++i)
            {
                const float a0 = i * 6.2831853f / segments;
                const float a1 = (i + 1) * 6.2831853f / segments;
                addLine(out, R + std::cos(a0) * radius,
                        R + std::sin(a0) * radius, R + std::cos(a1) * radius,
                        R + std::sin(a1) * radius, 255, 255, 255);
            }

            addLine(out, c - R, c, c + R, c, 80, 80, 80);
            addLine(out, c, c - R, c, c + R, 80, 80, 80);

            auto addBox = [&](float x, float y, int r, int g, int b)
            {
                const float x0 = std::floor(x - boxSz / 2) + .5f;
                const float y0 = std::floor(y - boxSz / 2) + .5f;
                const float x1 = x0 + boxSz - 1, y1 = y0 + boxSz - 1;
                addLine(out, x0, y0, x1, y0, r, g, b);
                addLine(out, x1, y0, x1, y1, r, g, b);
                addLine(out, x1, y1, x0, y1, r, g, b);
                addLine(out, x0, y1, x0, y0, r, g, b);
            };

            for (const auto& t : kColorTargets)
            {
                float cb, cr;
                toCbCr(t.r, t.g, t.b, method, cb, cr);
                const float dx = cb / chromaNorm * R * kScale;
                const float dy = -cr / chromaNorm * R * kScale;
                addLine(out, c, c, c + dx, c + dy, 60, 60, 60);

                // The matrices are linear, so 75 % is 0.75 of the vector.
                addBox(c + dx * .75f, c + dy * .75f, 255, 200, 0);
                addBox(c + dx, c + dy, 200, 200, 200);

                const char name[2] = {t.name, 0};
                addText(out, name, c + dx * 1.12f - 4, c + dy * 1.12f + 5, 12,
                        t.labelR, t.labelG, t.labelB, 1.6f);
            }

            const char* tag = method == VectorscopeMethod::ITU601
                                  ? "BT.601"
                                  : method == VectorscopeMethod::ITU709
                                        ? "BT.709"
                                        : "BT.2020";
            const float a = R * 0.88f;
            addText(out, "+Cb", c + a - 4, c + 12, 10, 160, 160, 160);
            addText(out, "-Cb", c - a - 14, c + 12, 10, 160, 160, 160);
            addText(out, "+Cr", c - 14, c - a + 10, 10, 160, 160, 160);
            addText(out, "-Cr", c - 14, c + a, 10, 160, 160, 160);
            addText(out, tag, c - a, c + a, 10, 160, 160, 160);
        }

    } // namespace

    struct Vectorscope::Private
    {
        ViewerUI*          ui = nullptr;
        int                diameter = kMinDiameter;
        VectorscopeMethod  method = VectorscopeMethod::ITU709;
        float              chromaNorm = 0.f;
        float              referenceWhiteNits = 203.f;
        std::vector<float> samples; // RGBA
        uint64_t           generation = 1;

        VkPipelineLayout         layout = VK_NULL_HANDLE;
        VkPipeline               dots = VK_NULL_HANDLE;
        ScopeBuffer              dotBuffers[VkScope::kMaxFrames];
        std::vector<ScopeVertex> vertices;

        //! How the shader must decode the pixels of the main viewport.
        int transfer() const
        {
            if (ui->uiPixelWindow->uiPixelValue->value() ==
                PixelValue::kOriginal)
                return 3;
            const auto space = ui->uiView->getContext().colorSpace;
            if (space == VK_COLOR_SPACE_HDR10_ST2084_EXT)
                return 1;
            if (space == VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT)
                return 2;
            return 0;
        }
    };

    // ── Widget ───────────────────────────────────────────────────────────
    Vectorscope::Vectorscope(int X, int Y, int W, int H, const char* L) :
        VkScope(X, Y, W, H, L),
        _p(new Private)
    {
        _p->chromaNorm = maxChromaRadius(_p->method);
        tooltip(_("Mark an area in the image with SHIFT + the left mouse "
                  "button"));
    }

    Vectorscope::~Vectorscope()
    {
        closeView();
    }

    void Vectorscope::createResources()
    {
        TLRENDER_P();

        p.layout = createLayout(VK_SHADER_STAGE_VERTEX_BIT, sizeof(Push));

        VkVertexInputBindingDescription binding = {};
        binding.stride = 4 * sizeof(float);
        binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
        VkVertexInputAttributeDescription attribute = {};
        attribute.format = VK_FORMAT_R32G32B32A32_SFLOAT;
        VkPipelineVertexInputStateCreateInfo vi = {};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &binding;
        vi.vertexAttributeDescriptionCount = 1;
        vi.pVertexAttributeDescriptions = &attribute;

        size_t fragmentSize = 0;
        const uint32_t* fragment = solidFragment(fragmentSize);
        p.dots = createPipeline(
            p.layout, vectorscopeDotsVertex_spv,
            sizeof(vectorscopeDotsVertex_spv), fragment, fragmentSize, vi,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    }

    void Vectorscope::destroyResources()
    {
        TLRENDER_P();

        if (p.dots != VK_NULL_HANDLE)
            vkDestroyPipeline(vkDevice(), p.dots, nullptr);
        if (p.layout != VK_NULL_HANDLE)
            vkDestroyPipelineLayout(vkDevice(), p.layout, nullptr);
        p.dots = VK_NULL_HANDLE;
        p.layout = VK_NULL_HANDLE;
        for (auto& b : p.dotBuffers)
            b.destroy(vkDevice());
    }

    void Vectorscope::render(VkCommandBuffer cmd, int frame)
    {
        TLRENDER_P();

        Push push = {};
        push.offset[0] = offsetX();
        push.offset[1] = offsetY();
        push.viewSize[0] = static_cast<float>(window_vk().w());
        push.viewSize[1] = static_cast<float>(window_vk().h());
        push.diameter = static_cast<float>(p.diameter);
        push.chromaNorm = p.chromaNorm;
        push.invRefWhite = 10000.f / p.referenceWhiteNits;
        push.method = static_cast<int32_t>(p.method);
        push.transfer = p.transfer();

        // The samples are only uploaded when they change.
        ScopeBuffer& s = p.dotBuffers[frame];
        const VkDeviceSize bytes = p.samples.size() * sizeof(float);
        if (bytes > 0 && s.reserve(vkGpu(), vkDevice(), bytes,
                                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
        {
            if (s.generation != p.generation)
            {
                std::memcpy(s.mapped, p.samples.data(), bytes);
                s.generation = p.generation;
            }
            const VkDeviceSize zero = 0;
            vkCmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                               sizeof(push), &push);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.dots);
            vkCmdBindVertexBuffers(cmd, 0, 1, &s.buffer, &zero);
            vkCmdDraw(cmd, 4, static_cast<uint32_t>(p.samples.size() / 4), 0,
                      0);
        }

        // The grid is drawn last, over the dots.
        buildGrid(p.vertices, p.diameter, p.method, p.chromaNorm);
        drawLines(cmd, frame, p.vertices);
    }

    void Vectorscope::resize(int X, int Y, int W, int H)
    {
        TLRENDER_P();

        W = std::max(kMinDiameter, std::min(W, H));
        H = W;
        p.diameter = W;
        VkScope::resize(X, Y, W, H);
    }

    void Vectorscope::setMethod(VectorscopeMethod m)
    {
        _p->method = m;
        _p->chromaNorm = maxChromaRadius(m);
        redrawView();
    }

    VectorscopeMethod Vectorscope::method() const
    {
        return _p->method;
    }

    void Vectorscope::setReferenceWhiteNits(float nits)
    {
        _p->referenceWhiteNits = nits > 0.f ? nits : 203.f;
        redrawView();
    }

    float Vectorscope::referenceWhiteNits() const
    {
        return _p->referenceWhiteNits;
    }

    void Vectorscope::main(ViewerUI* m)
    {
        _p->ui = m;
    }

    ViewerUI* Vectorscope::main()
    {
        return _p->ui;
    }

    //! Gather the sampled pixels.  The colour math happens in the shader.
    void Vectorscope::update(const area::Info& info)
    {
        TLRENDER_P();

        const uint8_t* image =
            reinterpret_cast<const uint8_t*>(p.ui->uiView->image());
        p.samples.clear();

        if (image && info.box.isValid())
        {
            const int stepX = std::max(
                1, (info.box.max.x - info.box.min.x) / p.diameter);
            const int stepY = std::max(
                1, (info.box.max.y - info.box.min.y) / p.diameter);
            const size_t pixelSize =
                image::getChannelCount(info.pixelType) *
                (image::getBitDepth(info.pixelType) / 8);
            const size_t W = info.box.w();
            const size_t H = info.box.h();

            p.samples.reserve((W / stepX + 1) * (H / stepY + 1) * 4);
            for (size_t Y = 0; Y < H; Y += stepY)
            {
                for (size_t X = 0; X < W; X += stepX)
                {
                    const image::Color4f c = color::fromVoidPtr(
                        image + (X + Y * W) * pixelSize, info.pixelType);
                    p.samples.insert(p.samples.end(), {c.r, c.g, c.b, c.a});
                }
            }
        }

        ++p.generation;
        redrawView();
    }

} // namespace mrv

#endif // VULKAN_BACKEND
