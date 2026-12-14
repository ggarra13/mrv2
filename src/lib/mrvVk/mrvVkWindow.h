// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include <FL/Fl_Vk_Window.H>

#include "mrvOptions/mrvEnums.h"

namespace mrv
{
    namespace vulkan
    {
        inline void makeSwapchainDependencies(VkSubpassDependency deps[2],
                                              bool depth)
        {
            const VkPipelineStageFlags depthStages = depth ?
                                                     (VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT) : 0;
            const VkAccessFlags depthAccess = depth ?
                                              (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) : 0;

            deps[0] = {};
            deps[0].srcSubpass    = VK_SUBPASS_EXTERNAL;
            deps[0].dstSubpass    = 0;
            deps[0].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                    VK_PIPELINE_STAGE_TRANSFER_BIT | depthStages;
            deps[0].dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                    depthStages;
            deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_TRANSFER_WRITE_BIT | depthAccess;
            deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | depthAccess;

            deps[1] = {};
            deps[1].srcSubpass    = 0;
            deps[1].dstSubpass    = VK_SUBPASS_EXTERNAL;
            deps[1].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                    depthStages;
            deps[1].dstStageMask  = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
            deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    (depth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : 0);
            deps[1].dstAccessMask = 0;
        }

        //
        // This class implements coomon Vulkan functionality
        //
        class VkWindow : public Fl_Vk_Window
        {

        public:
            VkWindow(int X, int Y, int W, int H, const char* L = 0);
            VkWindow(int W, int H, const char* L = 0);

            Fl_Vk_Context& getContext() { return ctx; }

            void show() FL_OVERRIDE;

            void refresh() {};

            void valid(int x) {};
            int valid() const { return 1; }

#ifdef __APPLE__
        protected:
            void set_window_transparency(double alpha);
#endif
            //! Main swapchain render pass (common to all Vulkan windows).
            void prepare_render_pass();

            void _init();

            VkFormat _oldRenderPassFormat = VK_FORMAT_UNDEFINED;
        };

    } // namespace vulkan

} // namespace mrv
