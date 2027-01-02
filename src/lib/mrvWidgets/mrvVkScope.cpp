// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include "mrvCore/mrvBackend.h"

#ifdef VULKAN_BACKEND

#    include "mrvWidgets/mrvPack.h"
#    include "mrvWidgets/mrvVkScope.h"
#    include "mrvWidgets/mrvVkScopeShaders.h"

#    include <FL/Fl.H>
#    include <FL/Fl_Scroll.H>
#    include <FL/fl_draw.H>

#    include <algorithm>
#    include <cmath>
#    include <cstring>
#    include <stdexcept>

namespace mrv
{
    void ScopeBuffer::destroy(VkDevice device)
    {
        if (buffer != VK_NULL_HANDLE)
            vkDestroyBuffer(device, buffer, nullptr);
        if (memory != VK_NULL_HANDLE)
            vkFreeMemory(device, memory, nullptr); // also unmaps
        *this = ScopeBuffer();
    }

    bool ScopeBuffer::reserve(
        VkPhysicalDevice gpu, VkDevice device, VkDeviceSize bytes,
        VkBufferUsageFlags usage, bool hostVisible)
    {
        if (bytes <= size)
            return true;
        destroy(device);

        VkBufferCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = bytes;
        info.usage = usage;
        if (vkCreateBuffer(device, &info, nullptr, &buffer) != VK_SUCCESS)
            return false;

        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, buffer, &req);
        VkPhysicalDeviceMemoryProperties props;
        vkGetPhysicalDeviceMemoryProperties(gpu, &props);
        const VkMemoryPropertyFlags flags =
            hostVisible ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                        : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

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
            vkAllocateMemory(device, &alloc, nullptr, &memory) != VK_SUCCESS ||
            vkBindBufferMemory(device, buffer, memory, 0) != VK_SUCCESS ||
            (hostVisible &&
             vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped) !=
                 VK_SUCCESS))
        {
            destroy(device);
            return false;
        }
        size = bytes;
        return true;
    }

    void addLine(
        std::vector<ScopeVertex>& out, float x0, float y0, float x1, float y1,
        int r, int g, int b, float width)
    {
        const float dx = x1 - x0, dy = y1 - y0;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len <= 0.f)
            return;
        const float h = width * .5f;
        const float ux = dx / len * h, uy = dy / len * h;
        const float cr = r / 255.f, cg = g / 255.f, cb = b / 255.f;
        const ScopeVertex a{x0 - ux - uy, y0 - uy + ux, cr, cg, cb};
        const ScopeVertex c{x0 - ux + uy, y0 - uy - ux, cr, cg, cb};
        const ScopeVertex d{x1 + ux - uy, y1 + uy + ux, cr, cg, cb};
        const ScopeVertex e{x1 + ux + uy, y1 + uy - ux, cr, cg, cb};
        for (const auto& v : {a, c, d, c, e, d})
            out.push_back(v);
    }

    class ScopeView : public Fl_Vk_Window
    {
    public:
        ScopeView(int X, int Y, int W, int H, VkScope& s) :
            Fl_Vk_Window(X, Y, W, H),
            owner(s)
        {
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
            owner.createShared();
            owner.createResources();
        }

        void destroy() override
        {
            owner.destroyResources();
            owner.destroyShared();
        }

        void draw() override
        {
            VkCommandBuffer cmd = getCurrentCommandBuffer();
            const int frame = frameIndex % VkScope::kMaxFrames;

            owner.compute(cmd, frame);

            m_clearColor = {{0.f, 0.f, 0.f, 1.f}};
            begin_render_pass(cmd);

            VkViewport viewport = {};
            viewport.width = static_cast<float>(pixel_w());
            viewport.height = static_cast<float>(pixel_h());
            viewport.maxDepth = 1.f;
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            VkRect2D scissor = {};
            scissor.extent = {
                static_cast<uint32_t>(pixel_w()),
                static_cast<uint32_t>(pixel_h())};
            vkCmdSetScissor(cmd, 0, 1, &scissor);

            owner.render(cmd, frame);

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
            attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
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
            dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            dep.dstStageMask = dep.srcStageMask;
            dep.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

            VkRenderPassCreateInfo info = {};
            info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            info.attachmentCount = depth ? 2 : 1;
            info.pAttachments = attachments;
            info.subpassCount = 1;
            info.pSubpasses = &subpass;
            info.dependencyCount = 1;
            info.pDependencies = &dep;
            if (vkCreateRenderPass(device(), &info, nullptr, &renderPass()) !=
                VK_SUCCESS)
                throw std::runtime_error("Scope render pass");
        }

        VkScope& owner;
    };

    // ── Vulkan objects ───────────────────────────────────────────────────
    Fl_Vk_Window& VkScope::window_vk() const
    {
        return *view;
    }

    VkDevice VkScope::vkDevice() const
    {
        return view->device();
    }

    VkPhysicalDevice VkScope::vkGpu() const
    {
        return view->gpu();
    }

    const uint32_t* VkScope::solidFragment(size_t& size) const
    {
        size = sizeof(scopeFragment_spv);
        return scopeFragment_spv;
    }

    VkShaderModule VkScope::createShader(const uint32_t* code, size_t size)
    {
        VkShaderModuleCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = size;
        info.pCode = code;
        VkShaderModule out = VK_NULL_HANDLE;
        if (vkCreateShaderModule(vkDevice(), &info, nullptr, &out) !=
            VK_SUCCESS)
            throw std::runtime_error("Scope shader");
        return out;
    }

    VkPipelineLayout VkScope::createLayout(
        VkShaderStageFlags stages, uint32_t pushSize,
        VkDescriptorSetLayout setLayout)
    {
        VkPushConstantRange range = {};
        range.stageFlags = stages;
        range.size = pushSize;
        VkPipelineLayoutCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        info.setLayoutCount = setLayout != VK_NULL_HANDLE ? 1 : 0;
        info.pSetLayouts = &setLayout;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &range;
        VkPipelineLayout out = VK_NULL_HANDLE;
        if (vkCreatePipelineLayout(vkDevice(), &info, nullptr, &out) !=
            VK_SUCCESS)
            throw std::runtime_error("Scope pipeline layout");
        return out;
    }

    VkPipeline VkScope::createPipeline(
        VkPipelineLayout layout, const uint32_t* vertex, size_t vertexSize,
        const uint32_t* fragment, size_t fragmentSize,
        const VkPipelineVertexInputStateCreateInfo& vi,
        VkPrimitiveTopology topology)
    {
        VkPipelineShaderStageCreateInfo stages[2] = {};
        for (auto& stage : stages)
        {
            stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stage.pName = "main";
        }
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = createShader(vertex, vertexSize);
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = createShader(fragment, fragmentSize);

        VkPipelineInputAssemblyStateCreateInfo ia = {};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = topology;

        VkPipelineViewportStateCreateInfo vp = {};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs = {};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.lineWidth = 1.f;

        VkPipelineMultisampleStateCreateInfo ms = {};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo ds = {};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

        VkPipelineColorBlendAttachmentState blend = {};
        blend.colorWriteMask =
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb = {};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &blend;

        const VkDynamicState states[] = {
            VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic = {};
        dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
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
        info.renderPass = view->renderPass();

        VkPipeline out = VK_NULL_HANDLE;
        const VkResult result = vkCreateGraphicsPipelines(
            vkDevice(), view->pipelineCache(), 1, &info, nullptr, &out);
        for (const auto& stage : stages)
            vkDestroyShaderModule(vkDevice(), stage.module, nullptr);
        if (result != VK_SUCCESS)
            throw std::runtime_error("Scope pipeline");
        return out;
    }

    // ── Lines ────────────────────────────────────────────────────────────
    void VkScope::createShared()
    {
        linesLayout =
            createLayout(VK_SHADER_STAGE_VERTEX_BIT, 4 * sizeof(float));

        VkVertexInputBindingDescription binding = {};
        binding.stride = sizeof(ScopeVertex);
        VkVertexInputAttributeDescription attributes[2] = {};
        attributes[0].format = VK_FORMAT_R32G32_SFLOAT;
        attributes[1].location = 1;
        attributes[1].format = VK_FORMAT_R32G32B32_SFLOAT;
        attributes[1].offset = 2 * sizeof(float);
        VkPipelineVertexInputStateCreateInfo vi = {};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &binding;
        vi.vertexAttributeDescriptionCount = 2;
        vi.pVertexAttributeDescriptions = attributes;

        lines = createPipeline(
            linesLayout, scopeLinesVertex_spv, sizeof(scopeLinesVertex_spv),
            scopeFragment_spv, sizeof(scopeFragment_spv), vi,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    }

    void VkScope::destroyShared()
    {
        if (lines != VK_NULL_HANDLE)
            vkDestroyPipeline(vkDevice(), lines, nullptr);
        if (linesLayout != VK_NULL_HANDLE)
            vkDestroyPipelineLayout(vkDevice(), linesLayout, nullptr);
        lines = VK_NULL_HANDLE;
        linesLayout = VK_NULL_HANDLE;
        for (auto& b : lineBuffers)
            b.destroy(vkDevice());
    }

    void VkScope::drawLines(
        VkCommandBuffer cmd, int frame, const std::vector<ScopeVertex>& v)
    {
        ScopeBuffer& b = lineBuffers[frame];
        const VkDeviceSize bytes = v.size() * sizeof(ScopeVertex);
        if (v.empty() ||
            !b.reserve(
                vkGpu(), vkDevice(), bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
            return;
        std::memcpy(b.mapped, v.data(), bytes);

        const float push[4] = {
            offsetX(), offsetY(), static_cast<float>(view->w()),
            static_cast<float>(view->h())};
        vkCmdPushConstants(
            cmd, linesLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push),
            push);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, lines);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &b.buffer, &zero);
        vkCmdDraw(cmd, static_cast<uint32_t>(v.size()), 1, 0, 0);
    }

    // ── Widget ───────────────────────────────────────────────────────────
    VkScope::VkScope(int X, int Y, int W, int H, const char* L) :
        Fl_Group(X, Y, W, H, L)
    {
        view = new ScopeView(X, Y, W, H, *this);
        view->hide(); // sync_view() shows it once it can be placed
        end();
        resizable(nullptr);
        Fl::add_check(sync_cb, this);
    }

    VkScope::~VkScope()
    {
        closeView();
    }

    void VkScope::closeView()
    {
        if (!view)
            return;
        Fl::remove_check(sync_cb, this);
        Fl::remove_timeout(sync_cb, this);
        if (view->shown())
            view->hide();
        delete view;
        view = nullptr;
    }

    void VkScope::redrawView()
    {
        if (view)
            view->redraw();
    }

    void VkScope::sync_cb(void* v)
    {
        static_cast<VkScope*>(v)->sync_view();
    }

    void VkScope::sync_view()
    {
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
            if (view->shown())
                view->hide();
            return;
        }

        const int W = X1 - X0;
        const int H = Y1 - Y0;
        const bool moved = view->x() != X0 || view->y() != Y0 ||
                           view->w() != W || view->h() != H ||
                           offsetX_ != X0 - x() || offsetY_ != Y0 - y();
        offsetX_ = X0 - x();
        offsetY_ = Y0 - y();
        if (moved)
            view->resize(X0, Y0, W, H);
        if (!view->shown())
            view->show();
        if (moved)
            view->redraw();
    }

    void VkScope::draw()
    {
        // The Vulkan window covers the visible area.
        fl_rectf(x(), y(), w(), h(), FL_BLACK);
    }

    void VkScope::resize(int X, int Y, int W, int H)
    {
        // Not Fl_Group::resize(), as sync_view() places the child.
        Fl_Widget::resize(X, Y, W, H);
        redrawView();

        // Sync again after any redraw which moved us.
        Fl::remove_timeout(sync_cb, this);
        Fl::add_timeout(0.0, sync_cb, this);
    }

} // namespace mrv

#endif // VULKAN_BACKEND
