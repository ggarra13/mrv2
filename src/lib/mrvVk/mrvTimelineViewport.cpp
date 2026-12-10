// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

// Debug scaling of the window to image size.
// #define DEBUG_SCALING 1

#include "mrvWidgets/mrViewer.h"

#include <tlDevice/IOutput.h>

#include "mrvUI/mrvDesktop.h"

#include "mrvViewport/mrvTimelineViewport.h"

namespace
{
    inline uint32_t byteSwap32(uint32_t x)
    {
        return ((x >> 24) & 0x000000FF) |
            ((x >> 8)  & 0x0000FF00) |
            ((x << 8)  & 0x00FF0000) |
            ((x << 24) & 0xFF000000);
    }

    inline int normalizeAngle0to360(float angle)
    {
        int out = static_cast<int>(std::fmod(angle, 360.0f));
        if (out < 0)
        {
            out += 360;
        }
        return out;
    }

    void stop_playback_while_scrubbing_cb(mrv::vulkan::TimelineViewport* view)
    {
        view->stopPlaybackWhileScrubbing();
    }

} // namespace

namespace mrv
{
    using namespace tl;

    namespace vulkan
    {

        TimelineViewport::TimelineViewport(
            int X, int Y, int W, int H, const char* L) :
            VkWindow(X, Y, W, H, L),
            _p(new Private)
        {
            TLRENDER_P();

            p.ui = App::ui;
            _init();
        }

        TimelineViewport::TimelineViewport(int W, int H, const char* L) :
            VkWindow(W, H, L),
            _p(new Private)
        {
            TLRENDER_P();

            p.ui = App::ui;
            _init();
        }

        void TimelineViewport::resize(int X, int Y, int W, int H)
        {
            VkWindow::resize(X, Y, W, H);
            if (hasFrameView())
            {
                _frameView();
            }
        }

        const timeline::ShaderOptions TimelineViewport::getShaderOptions() const noexcept
        {
            return _p->shaderOptions;
        }

        void TimelineViewport::setShaderOptions(const timeline::ShaderOptions& value) noexcept
        {
            TLRENDER_P();

            if (value == p.shaderOptions)
                return;

            p.shaderOptions = value;
            redrawWindows();
        }

        void TimelineViewport::_showPixelBar() const noexcept
        {
            TLRENDER_P();

            const int autoHide = p.ui->uiPrefs->AutoHidePixelBar->value();
            const bool hasPixelBar = p.ui->uiPrefs->PixelToolbar->value();
            const bool visiblePixelBar = p.ui->uiPixelBar->visible_r();

            if (!hasPixelBar || visiblePixelBar ||
                (autoHide != kAutoHideOpenGLAndVulkan) || p.presentation)
                return;

            toggle_pixel_bar(nullptr, p.ui);
        }

        void TimelineViewport::_hidePixelBar() const noexcept
        {
            TLRENDER_P();

            const int autoHide = p.ui->uiPrefs->AutoHidePixelBar->value();
            const bool visiblePixelBar = p.ui->uiPixelBar->visible_r();

            if (!visiblePixelBar || (autoHide != kAutoHideOpenGLAndVulkan))
                return;

            toggle_pixel_bar(nullptr, p.ui);
        }

        void TimelineViewport::_togglePixelBar() const noexcept
        {
            TLRENDER_P();

            const int autoHide = p.ui->uiPrefs->AutoHidePixelBar->value();
            const bool hasPixelBar = p.ui->uiPrefs->PixelToolbar->value();
            const bool visiblePixelBar = p.ui->uiPixelBar->visible_r();

            if ((hasPixelBar && (autoHide != kAutoHideOpenGLAndVulkan)) ||
                p.presentation)
                return;

            // This is called *before* the togglePlayback begins, so we need
            // to check for Stop instead of playing.
            const auto playback = p.player->playback();
            if (playback == timeline::Playback::Stop)
            {
                if (visiblePixelBar)
                {
                    toggle_pixel_bar(nullptr, p.ui);
                }
            }
            else
            {
                if (!visiblePixelBar && hasPixelBar)
                {
                    toggle_pixel_bar(nullptr, p.ui);
                }
            }
        }

        float TimelineViewport::_getRotation() const noexcept
        {
            return normalizeAngle0to360(_p->rotation + _p->videoRotation);
        }

        math::Vector2i TimelineViewport::_getFocus(int X, int Y) const noexcept
        {
            TimelineViewport* self = const_cast< TimelineViewport* >(this);
            math::Vector2i pos;
            const float devicePixelRatio = self->pixels_per_unit();
            pos.x = X * devicePixelRatio;
            pos.y = Y * devicePixelRatio;
            return pos;
        }

        math::Vector2f TimelineViewport::_getFocusf(int X, int Y) const noexcept
        {
            TimelineViewport* self = const_cast< TimelineViewport* >(this);
            math::Vector2f pos;
            const float devicePixelRatio = self->pixels_per_unit();
            pos.x = X * devicePixelRatio;
            pos.y = Y * devicePixelRatio;
            return pos;
        }

        math::Matrix4x4f TimelineViewport::_rasterProjectionMatrix() const noexcept
        {
            TLRENDER_P();

            const math::Size2i& viewportSize = getViewportSize();

            const math::Matrix4x4f vm =
                math::translate(math::Vector3f(p.viewPos.x, p.viewPos.y, 0.F)) *
                math::scale(math::Vector3f(p.viewZoom, p.viewZoom, 1.F));
            const auto pm = math::ortho(
                0.F, static_cast<float>(viewportSize.w),
                0.F, static_cast<float>(viewportSize.h), -1.F, 1.F);
            return pm * vm;
        }

        int TimelineViewport::_getSelectedShapeBBox(math::Vector2f& min,
                                                    math::Vector2f& max)
        {
            TLRENDER_P();

            // p.selectedHasCorners indicates whether the selected shape
            // has resizing corners.
            p.selectedHasCorners = false;
            if (auto s = std::dynamic_pointer_cast<VKArrowShape>(p.selectedShape))
            {
                p.selectedHasCorners = true;
            }

            // p.selectedShape is the std::shared_ptr<draw::Shape> you set from
            // the _pickShape result (empty on a miss).
            if (auto s = std::dynamic_pointer_cast<VKPathShape>(p.selectedShape))
            {
                if (!s->getBBox(min, max))
                    return 0;
            }
            else if (auto s = std::dynamic_pointer_cast<VKShape>(p.selectedShape))
            {
                if (!s->getBBox(min, max))
                    return 0;
            }
            return 1;
        }


    }  // namespace vulkan


} // namespace mrv
