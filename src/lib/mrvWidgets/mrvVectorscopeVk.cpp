// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include "mrvCore/mrvBackend.h"

#ifdef VULKAN_BACKEND

#include "mrvWidgets/mrvPack.h"
#include "mrvWidgets/mrvVectorscope.h"
#include "mrvWidgets/mrvVectorscopeShaders.h"
#include "mrvWidgets/mrViewer.h"

#include "mrvCore/mrvColor.h"
#include "mrvCore/mrvColorSpaces.h"
#include "mrvOS/mrvI8N.h"

#include <tlCore/Image.h>
#include <tlCore/Math.h>

#include <FL/Fl.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Vk_Window.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace mrv
{
    namespace
    {
        constexpr int   kMinDiameter = 250;
        constexpr float kScale = 0.85f;
        constexpr int   kMaxFrames = 2;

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

        struct Vertex
        {
            float x, y;
            float r, g, b;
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

        // ── Grid geometry ────────────────────────────────────────────────
        // fl_draw cannot draw in a Vulkan window, so lines are thin quads and
        // the few characters needed are drawn as strokes.
        void addLine(std::vector<Vertex>& out, float x0, float y0, float x1,
                     float y1, int r, int g, int b, float width = 1.f)
        {
            const float dx = x1 - x0, dy = y1 - y0;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len <= 0.f)
                return;
            const float h = width * .5f;
            const float ux = dx / len * h, uy = dy / len * h;
            const float cr = r / 255.f, cg = g / 255.f, cb = b / 255.f;
            const Vertex a{x0 - ux - uy, y0 - uy + ux, cr, cg, cb};
            const Vertex c{x0 - ux + uy, y0 - uy - ux, cr, cg, cb};
            const Vertex d{x1 + ux - uy, y1 + uy + ux, cr, cg, cb};
            const Vertex e{x1 + ux + uy, y1 + uy - ux, cr, cg, cb};
            for (const auto& v : {a, c, d, c, e, d})
                out.push_back(v);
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
        void addText(std::vector<Vertex>& out, const char* text, float x,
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

        void buildGrid(std::vector<Vertex>& out, int diameter,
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

        // ── Host-visible vertex buffer ───────────────────────────────────
        struct Buffer
        {
            VkBuffer       buffer = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            void*          mapped = nullptr;
            VkDeviceSize   size = 0;
            uint64_t       generation = 0;

            void destroy(VkDevice device)
            {
                if (buffer != VK_NULL_HANDLE)
                    vkDestroyBuffer(device, buffer, nullptr);
                if (memory != VK_NULL_HANDLE)
                    vkFreeMemory(device, memory, nullptr); // also unmaps
                *this = Buffer();
            }

            bool reserve(VkPhysicalDevice gpu, VkDevice device,
                         VkDeviceSize bytes)
            {
                if (bytes <= size)
                    return true;
                destroy(device);

                VkBufferCreateInfo info = {};
                info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                info.size = bytes;
                info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
                if (vkCreateBuffer(device, &info, nullptr, &buffer) !=
                    VK_SUCCESS)
                    return false;

                VkMemoryRequirements req;
                vkGetBufferMemoryRequirements(device, buffer, &req);
                VkPhysicalDeviceMemoryProperties props;
                vkGetPhysicalDeviceMemoryProperties(gpu, &props);
                const VkMemoryPropertyFlags flags =
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

                VkMemoryAllocateInfo alloc = {};
                alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                alloc.allocationSize = req.size;
                uint32_t i = 0;
                for (; i < props.memoryTypeCount; ++i)
                {
                    if ((req.memoryTypeBits & (1u << i)) &&
                        (props.memoryTypes[i].propertyFlags & flags) == flags)
                        break;
                }
                alloc.memoryTypeIndex = i;
                if (i == props.memoryTypeCount ||
                    vkAllocateMemory(device, &alloc, nullptr, &memory) !=
                        VK_SUCCESS ||
                    vkBindBufferMemory(device, buffer, memory, 0) !=
                        VK_SUCCESS ||
                    vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0,
                                &mapped) != VK_SUCCESS)
                {
                    destroy(device);
                    return false;
                }
                size = bytes;
                return true;
            }
        };

        //! State shared by the widget and its Vulkan window.
        struct ScopeData
        {
            ViewerUI*          ui = nullptr;
            int                diameter = kMinDiameter;
            VectorscopeMethod  method = VectorscopeMethod::ITU709;
            float              chromaNorm = 0.f;
            float              referenceWhiteNits = 203.f;
            std::vector<float> samples; // RGBA
            uint64_t           generation = 1;

            // Top-left corner of the visible part of the scope.
            int offsetX = 0, offsetY = 0;
        };

        // ── Vulkan window ────────────────────────────────────────────────
        class ScopeView : public Fl_Vk_Window
        {
        public:
            ScopeView(int X, int Y, int W, int H, const ScopeData& data) :
                Fl_Vk_Window(X, Y, W, H),
                d(data)
            {
            }

            ~ScopeView() override
            {
                // destroy() cannot be dispatched from the base destructor.
                if (shown())
                    hide();
            }

            void init_colorspace() override
            {
                Fl_Vk_Window::init_colorspace();
                colorSpace() = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
                format() = VK_FORMAT_B8G8R8A8_UNORM;
            }

            void prepare() override
            {
                createRenderPass();

                VkPushConstantRange range = {};
                range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
                range.size = sizeof(Push);
                VkPipelineLayoutCreateInfo info = {};
                info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
                info.pushConstantRangeCount = 1;
                info.pPushConstantRanges = &range;
                if (vkCreatePipelineLayout(device(), &info, nullptr,
                                           &layout) != VK_SUCCESS)
                    throw std::runtime_error("Vectorscope pipeline layout");

                dots = createPipeline(
                    vectorscopeDotsVertex_spv,
                    sizeof(vectorscopeDotsVertex_spv), true);
                grid = createPipeline(
                    vectorscopeGridVertex_spv,
                    sizeof(vectorscopeGridVertex_spv), false);
            }

            void destroy() override
            {
                if (dots != VK_NULL_HANDLE)
                    vkDestroyPipeline(device(), dots, nullptr);
                if (grid != VK_NULL_HANDLE)
                    vkDestroyPipeline(device(), grid, nullptr);
                if (layout != VK_NULL_HANDLE)
                    vkDestroyPipelineLayout(device(), layout, nullptr);
                dots = grid = VK_NULL_HANDLE;
                layout = VK_NULL_HANDLE;
                for (int i = 0; i < kMaxFrames; ++i)
                {
                    dotBuffers[i].destroy(device());
                    gridBuffers[i].destroy(device());
                }
            }

            void draw() override
            {
                VkCommandBuffer cmd = getCurrentCommandBuffer();
                const int frame = frameIndex % kMaxFrames;

                m_clearColor = {{0.f, 0.f, 0.f, 1.f}};
                begin_render_pass(cmd);

                VkViewport viewport = {};
                viewport.width = static_cast<float>(pixel_w());
                viewport.height = static_cast<float>(pixel_h());
                viewport.maxDepth = 1.f;
                vkCmdSetViewport(cmd, 0, 1, &viewport);
                VkRect2D scissor = {};
                scissor.extent = {static_cast<uint32_t>(pixel_w()),
                                  static_cast<uint32_t>(pixel_h())};
                vkCmdSetScissor(cmd, 0, 1, &scissor);

                Push push = {};
                push.offset[0] = static_cast<float>(d.offsetX);
                push.offset[1] = static_cast<float>(d.offsetY);
                push.viewSize[0] = static_cast<float>(w());
                push.viewSize[1] = static_cast<float>(h());
                push.diameter = static_cast<float>(d.diameter);
                push.chromaNorm = d.chromaNorm;
                push.invRefWhite = 10000.f / d.referenceWhiteNits;
                push.method = static_cast<int32_t>(d.method);
                push.transfer = transfer();
                vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                                   sizeof(push), &push);

                const VkDeviceSize zero = 0;

                // The samples are only uploaded when they change.
                Buffer& s = dotBuffers[frame];
                const VkDeviceSize bytes = d.samples.size() * sizeof(float);
                if (bytes > 0 && s.reserve(gpu(), device(), bytes))
                {
                    if (s.generation != d.generation)
                    {
                        std::memcpy(s.mapped, d.samples.data(), bytes);
                        s.generation = d.generation;
                    }
                    vkCmdBindPipeline(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, dots);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &s.buffer, &zero);
                    vkCmdDraw(cmd, 4,
                              static_cast<uint32_t>(d.samples.size() / 4), 0,
                              0);
                }

                // The grid is drawn last, over the dots.
                buildGrid(vertices, d.diameter, d.method, d.chromaNorm);
                Buffer& g = gridBuffers[frame];
                const VkDeviceSize gridBytes =
                    vertices.size() * sizeof(Vertex);
                if (g.reserve(gpu(), device(), gridBytes))
                {
                    std::memcpy(g.mapped, vertices.data(), gridBytes);
                    vkCmdBindPipeline(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, grid);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &g.buffer, &zero);
                    vkCmdDraw(cmd, static_cast<uint32_t>(vertices.size()), 1,
                              0, 0);
                }

                end_render_pass(cmd);
            }

            int handle(int event) override
            {
                // A child window does not pass the wheel on to its parent, so
                // send it to the first scrollbar that can use it.
                if (event == FL_MOUSEWHEEL)
                {
                    for (Fl_Group* g = parent(); g; g = g->parent())
                    {
                        auto scroll = dynamic_cast<Fl_Scroll*>(g);
                        if (scroll && scroll->scrollbar.visible() &&
                            scroll->scrollbar.handle(event))
                            return 1;
                    }
                }
                return Fl_Vk_Window::handle(event);
            }

        private:
            //! How the shader must decode the pixels of the main viewport.
            int transfer() const
            {
                if (d.ui->uiPixelWindow->uiPixelValue->value() ==
                    PixelValue::kOriginal)
                    return 3;
                const auto space = d.ui->uiView->getContext().colorSpace;
                if (space == VK_COLOR_SPACE_HDR10_ST2084_EXT)
                    return 1;
                if (space == VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT)
                    return 2;
                return 0;
            }

            void createRenderPass()
            {
                if (renderPass() != VK_NULL_HANDLE)
                    return;

                const bool depth = mode() & (FL_DEPTH | FL_STENCIL);

                VkAttachmentDescription attachments[2] = {};
                attachments[0].format = format();
                attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
                attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                attachments[0].stencilStoreOp =
                    VK_ATTACHMENT_STORE_OP_DONT_CARE;
                attachments[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

                attachments[1] = attachments[0];
                attachments[1].format = m_depth.format;
                attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                attachments[1].initialLayout =
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                attachments[1].finalLayout =
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

                VkAttachmentReference color = {
                    0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
                VkAttachmentReference depthRef = {
                    1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

                VkSubpassDescription subpass = {};
                subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
                subpass.colorAttachmentCount = 1;
                subpass.pColorAttachments = &color;
                subpass.pDepthStencilAttachment = depth ? &depthRef : nullptr;

                // Wait for the swapchain image before writing to it.
                VkSubpassDependency dep = {};
                dep.srcSubpass = VK_SUBPASS_EXTERNAL;
                dep.srcStageMask =
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
                dep.dstStageMask = dep.srcStageMask;
                dep.srcAccessMask =
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                dep.dstAccessMask =
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

                VkRenderPassCreateInfo info = {};
                info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
                info.attachmentCount = depth ? 2 : 1;
                info.pAttachments = attachments;
                info.subpassCount = 1;
                info.pSubpasses = &subpass;
                info.dependencyCount = 1;
                info.pDependencies = &dep;
                if (vkCreateRenderPass(device(), &info, nullptr,
                                       &renderPass()) != VK_SUCCESS)
                    throw std::runtime_error("Vectorscope render pass");
            }

            VkShaderModule createShader(const uint32_t* code, size_t size)
            {
                VkShaderModuleCreateInfo info = {};
                info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
                info.codeSize = size;
                info.pCode = code;
                VkShaderModule out = VK_NULL_HANDLE;
                if (vkCreateShaderModule(device(), &info, nullptr, &out) !=
                    VK_SUCCESS)
                    throw std::runtime_error("Vectorscope shader");
                return out;
            }

            VkPipeline createPipeline(const uint32_t* code, size_t size,
                                      bool isDots)
            {
                VkPipelineShaderStageCreateInfo stages[2] = {};
                for (auto& stage : stages)
                {
                    stage.sType =
                        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                    stage.pName = "main";
                }
                stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
                stages[0].module = createShader(code, size);
                stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                stages[1].module = createShader(
                    vectorscopeFragment_spv, sizeof(vectorscopeFragment_spv));

                VkVertexInputBindingDescription binding = {};
                binding.stride = isDots ? 4 * sizeof(float) : sizeof(Vertex);
                binding.inputRate = isDots ? VK_VERTEX_INPUT_RATE_INSTANCE
                                           : VK_VERTEX_INPUT_RATE_VERTEX;
                VkVertexInputAttributeDescription attributes[2] = {};
                attributes[0].format = isDots ? VK_FORMAT_R32G32B32A32_SFLOAT
                                              : VK_FORMAT_R32G32_SFLOAT;
                attributes[1].location = 1;
                attributes[1].format = VK_FORMAT_R32G32B32_SFLOAT;
                attributes[1].offset = 2 * sizeof(float);

                VkPipelineVertexInputStateCreateInfo vi = {};
                vi.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
                vi.vertexBindingDescriptionCount = 1;
                vi.pVertexBindingDescriptions = &binding;
                vi.vertexAttributeDescriptionCount = isDots ? 1 : 2;
                vi.pVertexAttributeDescriptions = attributes;

                VkPipelineInputAssemblyStateCreateInfo ia = {};
                ia.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
                ia.topology = isDots ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
                                     : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

                VkPipelineViewportStateCreateInfo vp = {};
                vp.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
                vp.viewportCount = 1;
                vp.scissorCount = 1;

                VkPipelineRasterizationStateCreateInfo rs = {};
                rs.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
                rs.polygonMode = VK_POLYGON_MODE_FILL;
                rs.cullMode = VK_CULL_MODE_NONE;
                rs.lineWidth = 1.f;

                VkPipelineMultisampleStateCreateInfo ms = {};
                ms.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
                ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

                VkPipelineDepthStencilStateCreateInfo ds = {};
                ds.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

                VkPipelineColorBlendAttachmentState blend = {};
                blend.colorWriteMask =
                    VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                VkPipelineColorBlendStateCreateInfo cb = {};
                cb.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
                cb.attachmentCount = 1;
                cb.pAttachments = &blend;

                const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                                 VK_DYNAMIC_STATE_SCISSOR};
                VkPipelineDynamicStateCreateInfo dynamic = {};
                dynamic.sType =
                    VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
                dynamic.dynamicStateCount = 2;
                dynamic.pDynamicStates = states;

                VkGraphicsPipelineCreateInfo info = {};
                info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                info.stageCount = 2;
                info.pStages = stages;
                info.pVertexInputState = &vi;
                info.pInputAssemblyState = &ia;
                info.pViewportState = &vp;
                info.pRasterizationState = &rs;
                info.pMultisampleState = &ms;
                info.pDepthStencilState = &ds;
                info.pColorBlendState = &cb;
                info.pDynamicState = &dynamic;
                info.layout = layout;
                info.renderPass = renderPass();

                VkPipeline out = VK_NULL_HANDLE;
                const VkResult result = vkCreateGraphicsPipelines(
                    device(), pipelineCache(), 1, &info, nullptr, &out);
                for (const auto& stage : stages)
                    vkDestroyShaderModule(device(), stage.module, nullptr);
                if (result != VK_SUCCESS)
                    throw std::runtime_error("Vectorscope pipeline");
                return out;
            }

            const ScopeData&    d;
            VkPipelineLayout    layout = VK_NULL_HANDLE;
            VkPipeline          dots = VK_NULL_HANDLE;
            VkPipeline          grid = VK_NULL_HANDLE;
            Buffer              dotBuffers[kMaxFrames];
            Buffer              gridBuffers[kMaxFrames];
            std::vector<Vertex> vertices;
        };
    } // namespace

    struct Vectorscope::Private : ScopeData
    {
        ScopeView* view = nullptr;
    };

    // ── Widget ───────────────────────────────────────────────────────────
    Vectorscope::Vectorscope(int X, int Y, int W, int H, const char* L) :
        Fl_Group(X, Y, W, H, L),
        _p(new Private)
    {
        _p->chromaNorm = maxChromaRadius(_p->method);
        _p->view = new ScopeView(X, Y, W, H, *_p);
        _p->view->tooltip(_("Mark an area in the image with SHIFT + the left "
                            "mouse button"));
        _p->view->hide(); // sync_view() shows it once it can be placed
        end();
        resizable(nullptr);
        Fl::add_check(sync_cb, this);
    }

    Vectorscope::~Vectorscope()
    {
        Fl::remove_check(sync_cb, this);
        Fl::remove_timeout(sync_cb, this);
        // The view refers to _p, so delete it while _p is still alive.
        delete _p->view;
        _p->view = nullptr;
    }

    void Vectorscope::sync_cb(void* v)
    {
        static_cast<Vectorscope*>(v)->sync_view();
    }

    //! Place the Vulkan window over the visible part of the widget.  This runs
    //! from an Fl check, as scrolling, resizing the panel or the dock and
    //! docking can all change what is visible.
    void Vectorscope::sync_view()
    {
        TLRENDER_P();

        // mrv::Pack only moves its children when it is drawn or laid out, so
        // lay out the packs around us before reading our position.  They are
        // done from the outermost in, as each one can move the next.
        std::vector<Pack*> packs;
        for (Fl_Group* g = parent(); g && !g->as_window(); g = g->parent())
        {
            if (auto pack = dynamic_cast<Pack*>(g))
                packs.push_back(pack);
        }
        const int oldX = x(), oldY = y();
        for (auto i = packs.rbegin(); i != packs.rend(); ++i)
            (*i)->layout();
        if ((x() != oldX || y() != oldY) && window())
            window()->redraw();

        int X0 = x(), Y0 = y(), X1 = x() + w(), Y1 = y() + h();
        auto intersect = [&](int X, int Y, int W, int H)
        {
            X0 = std::max(X0, X);
            Y0 = std::max(Y0, Y);
            X1 = std::min(X1, X + W);
            Y1 = std::min(Y1, Y + H);
        };

        Fl_Window* host = nullptr;
        for (Fl_Group* g = parent(); g; g = g->parent())
        {
            if ((host = g->as_window()))
            {
                intersect(0, 0, host->w(), host->h());
                break;
            }
            if (auto scroll = dynamic_cast<Fl_Scroll*>(g))
            {
                const Fl_Boxtype b = scroll->box();
                int X = scroll->x() + Fl::box_dx(b);
                int Y = scroll->y() + Fl::box_dy(b);
                int W = scroll->w() - Fl::box_dw(b);
                int H = scroll->h() - Fl::box_dh(b);
                // Leave the scrollbars uncovered.
                if (scroll->scrollbar.visible())
                {
                    if (scroll->scrollbar.x() <= X)
                        X += scroll->scrollbar.w();
                    W -= scroll->scrollbar.w();
                }
                if (scroll->hscrollbar.visible())
                {
                    if (scroll->hscrollbar.y() <= Y)
                        Y += scroll->hscrollbar.h();
                    H -= scroll->hscrollbar.h();
                }
                intersect(X, Y, W, H);
            }
        }

        const bool visible =
            host && host->shown() && visible_r() && X1 > X0 && Y1 > Y0;
        if (!visible)
        {
            if (p.view->shown())
                p.view->hide();
            return;
        }

        const int W = X1 - X0;
        const int H = Y1 - Y0;
        const bool moved = p.view->x() != X0 || p.view->y() != Y0 ||
                           p.view->w() != W || p.view->h() != H ||
                           p.offsetX != X0 - x() || p.offsetY != Y0 - y();
        p.offsetX = X0 - x();
        p.offsetY = Y0 - y();
        if (moved)
            p.view->resize(X0, Y0, W, H);
        if (!p.view->shown())
            p.view->show();
        if (moved)
            p.view->redraw();
    }

    void Vectorscope::draw()
    {
        // The Vulkan window covers the visible area.
        fl_rectf(x(), y(), w(), h(), FL_BLACK);
    }

    void Vectorscope::resize(int X, int Y, int W, int H)
    {
        TLRENDER_P();

        W = std::max(kMinDiameter, std::min(W, H));
        H = W;
        p.diameter = W;

        // Not Fl_Group::resize(), as sync_view() places the child.
        Fl_Widget::resize(X, Y, W, H);
        if (p.view)
            p.view->redraw();

        // mrv::Pack moves its children while it is being drawn, which is after
        // the Fl checks have run.  Sync again right after that redraw, as no
        // other event may arrive to trigger a check.
        Fl::remove_timeout(sync_cb, this);
        Fl::add_timeout(0.0, sync_cb, this);
    }

    void Vectorscope::setMethod(VectorscopeMethod m)
    {
        _p->method = m;
        _p->chromaNorm = maxChromaRadius(m);
        _p->view->redraw();
    }

    VectorscopeMethod Vectorscope::method() const
    {
        return _p->method;
    }

    void Vectorscope::setReferenceWhiteNits(float nits)
    {
        _p->referenceWhiteNits = nits > 0.f ? nits : 203.f;
        _p->view->redraw();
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
        p.view->redraw();
    }

} // namespace mrv

#endif // VULKAN_BACKEND
