// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include <FL/Fl_Group.H>
#include <FL/Fl_Vk_Window.H>

#include <vector>

namespace mrv
{
    class ScopeView;

    //! Host or device buffer used by the scopes.
    struct ScopeBuffer
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr; //!< Null for device local buffers.
        VkDeviceSize size = 0;
        uint64_t generation = 0;

        void destroy(VkDevice);

        //! Grow the buffer to hold at least the given number of bytes.
        bool reserve(
            VkPhysicalDevice, VkDevice, VkDeviceSize, VkBufferUsageFlags,
            bool hostVisible = true);
    };

    //! Vertex of the lines drawn over a scope, in widget coordinates.
    struct ScopeVertex
    {
        float x, y;
        float r, g, b;
    };

    void addLine(
        std::vector<ScopeVertex>&, float x0, float y0, float x1, float y1,
        int r, int g, int b, float width = 1.f);

    //! Base class for scopes drawn with Vulkan.  The widget is a placeholder
    //! in the panel which owns a Vulkan child window.  The window covers only
    //! the part of the widget that is not scrolled away.
    class VkScope : public Fl_Group
    {
    public:
        static constexpr int kMaxFrames = 2;

        VkScope(int X, int Y, int W, int H, const char* L = 0);
        ~VkScope() override;

        void draw() override;
        void resize(int X, int Y, int W, int H) override;

    protected:
        //! Derived destructors must call this, so destroyResources() can
        //! still be dispatched to them.
        void closeView();

        void redrawView();

        //! Create and destroy the derived class' Vulkan objects.
        virtual void createResources() = 0;
        virtual void destroyResources() = 0;

        //! Record work that has to happen outside of the render pass.
        virtual void compute(VkCommandBuffer, int frame) {}

        //! Record the drawing, inside the render pass.
        virtual void render(VkCommandBuffer, int frame) = 0;

        // These are valid inside the four functions above.
        Fl_Vk_Window& window_vk() const;
        VkDevice vkDevice() const;
        VkPhysicalDevice vkGpu() const;
        VkShaderModule createShader(const uint32_t* code, size_t size);
        VkPipelineLayout createLayout(
            VkShaderStageFlags, uint32_t pushSize,
            VkDescriptorSetLayout = VK_NULL_HANDLE);
        VkPipeline createPipeline(
            VkPipelineLayout, const uint32_t* vertex, size_t vertexSize,
            const uint32_t* fragment, size_t fragmentSize,
            const VkPipelineVertexInputStateCreateInfo&, VkPrimitiveTopology);
        void
        drawLines(VkCommandBuffer, int frame, const std::vector<ScopeVertex>&);

        //! Top-left corner of the visible part, in widget coordinates.
        float offsetX() const { return static_cast<float>(offsetX_); }
        float offsetY() const { return static_cast<float>(offsetY_); }

        const uint32_t* solidFragment(size_t& size) const;

    private:
        friend class ScopeView;

        void createShared();
        void destroyShared();

        static void sync_cb(void* v);
        void sync_view();

        ScopeView* view = nullptr;
        int offsetX_ = 0, offsetY_ = 0;
        VkPipelineLayout linesLayout = VK_NULL_HANDLE;
        VkPipeline lines = VK_NULL_HANDLE;
        ScopeBuffer lineBuffers[kMaxFrames];
    };

} // namespace mrv
