// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

// Debug scaling of the window to image size.
// #define DEBUG_SCALING 1

#ifdef _WIN32
#include <winsock2.h>
#endif

#include "mrvCore/mrvBackend.h"

#include "mrvWidgets/mrViewer.h"

#ifdef VULKAN_BACKEND
#  include "mrvVk/mrvVkUtil.h"
#endif

#include "mrvApp/mrvSettingsObject.h"

#include "mrvPanels/mrvAnnotationsPanel.h"
#include "mrvPanels/mrvPanelsCallbacks.h"

#include "mrvUI/mrvDesktop.h"
#include "mrvUI/mrvUtil.h"

#include "mrvWidgets/mrvHorSlider.h"
#include "mrvWidgets/mrvMultilineInput.h"
#include "mrvWidgets/mrvTooltip.h"

#include "mrvViewport/mrvTimelineViewport.h"

#ifdef MRV2_NETWORK
#    include "mrvNetwork/mrvTCP.h"
#    include "mrvNetwork/mrvDummyClient.h"
#endif

#include "mrvFLTK/mrvCallbacks.h"
#include "mrvFl/mrvLaserFadeData.h"
#include "mrvFl/mrvOCIO.h"
#include "mrvFl/mrvTimelinePlayer.h"


#include "mrvIcons/Circle.h"
#include "mrvIcons/FilledCircle.h"
#include "mrvIcons/FilledPolygon.h"
#include "mrvIcons/FilledRectangle.h"
#include "mrvIcons/OutlineCircle.h"
#include "mrvIcons/OutlinePolygon.h"
#include "mrvIcons/OutlineRectangle.h"
#include "mrvIcons/Polygon.h"
#include "mrvIcons/Rectangle.h"
#include "mrvIcons/Redo.h"
#include "mrvIcons/Redo_deactive.h"
#include "mrvIcons/Undo.h"
#include "mrvIcons/Undo_deactive.h"

#include "mrvCore/mrvColorSpaces.h"
#include "mrvCore/mrvHotkey.h"
#include "mrvCore/mrvMath.h"
#include "mrvCore/mrvUtil.h"
#include "mrvFLTK/mrvWait.h"

#include "mrvFl/mrvIO.h"

#ifndef __EMSCRIPTEN__
#    include <tlDevice/IOutput.h>
#endif

#include <tlTimeline/Edit.h>

#include <tlCore/HDR.h>
#include <tlCore/Matrix.h>
#include <tlCore/StringFormat.h>

#include <FL/Fl.H>

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
    const char* kModule = "view";
    const float kHelpTimeout = 0.1F;
    const float kHelpTextFade = 1.5F; // 1.5 Seconds
} // namespace

namespace
{
#ifdef __APPLE__
    // Apple macOS now creates animations which can make the viewport fail.
    const double kFullScreenTimeout = 0.5;
#else
    const double kFullScreenTimeout = 0.01;
#endif
    
    void restore_focus_cb(void* data)
    {
        auto view = static_cast<MyViewport*>(data);
        view->top_window()->show(); // raise it and ask for key status
        Fl::focus(nullptr);         // don't let take_focus() be a no-op
        view->take_focus();
    }
    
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

    void stop_playback_while_scrubbing_cb(mrv::BACKEND_NAMESPACE::TimelineViewport* view)
    {
        view->stopPlaybackWhileScrubbing();
    }

} // namespace

namespace mrv
{
    namespace
    {
        //! Scale an area selection from one image size to another.
        math::Box2i rescaleSelection(
            const math::Box2i& selection, const image::Size& from,
            const image::Size& to, const math::Size2i& renderSize)
        {
            // The selection is always scaled from the one that was last made
            // by hand, so that rounding does not add up over several switches.
            static math::Box2i source, result;
            static image::Size sourceSize, resultSize;
            if (selection != result || from != resultSize)
            {
                source = selection;
                sourceSize = from;
            }

            // The selection is in displayed pixels, so widths include the
            // pixel aspect ratio.
            const double sx =
                (to.w * to.pixelAspectRatio) /
                (sourceSize.w * sourceSize.pixelAspectRatio);
            const double sy = static_cast<double>(to.h) / sourceSize.h;

            // The box includes its max. pixel, so scale the edge past it.
            auto scale = [](int min, int max, double s, int size, int& outMin,
                            int& outMax)
            {
                const int last = std::max(size - 1, 0);
                outMin = std::clamp(
                    static_cast<int>(std::lround(min * s)), 0, last);
                outMax = std::clamp(
                    static_cast<int>(std::lround((max + 1) * s)) - 1, outMin,
                    last);
            };
            scale(source.min.x, source.max.x, sx, renderSize.w, result.min.x,
                  result.max.x);
            scale(source.min.y, source.max.y, sy, renderSize.h, result.min.y,
                  result.max.y);
            resultSize = to;
            return result;
        }
    } // namespace

    namespace BACKEND_NAMESPACE
    {

        using namespace tl;

        timeline::HDROptions TimelineViewport::Private::hdrOptions;
        timeline::ShaderOptions TimelineViewport::Private::shaderOptions;
        EnvironmentMapOptions TimelineViewport::Private::environmentMapOptions;
        math::Box2i TimelineViewport::Private::selection =
            math::Box2i(0, 0, -1, -1);
        image::Size TimelineViewport::Private::videoSize;
        timeline::EditMode TimelineViewport::Private::editMode = timeline::EditMode::Move;
        ActionMode TimelineViewport::Private::actionMode = ActionMode::kScrub;
        std::vector<timeline::OCIOOptions>
        TimelineViewport::Private::monitorOCIOOptions;
        timeline::Playback TimelineViewport::Private::playbackMode =
            timeline::Playback::Stop;
        bool TimelineViewport::Private::isScrubbing = false;
        float TimelineViewport::Private::masking = 0.F;
        TimelineViewport::Private::PlaybackStats
        TimelineViewport::Private::stats;
        bool TimelineViewport::Private::presentation = false;
        float TimelineViewport::Private::rotation = 0.F;
        bool TimelineViewport::Private::resizeWindow = true;
        bool TimelineViewport::Private::safeAreas = false;
        bool TimelineViewport::Private::dataWindow = false;
        bool TimelineViewport::Private::displayWindow = false;
        bool TimelineViewport::Private::ignoreDisplayWindow = false;
        float TimelineViewport::Private::pixelAspectRatio = -1.F;
        bool TimelineViewport::Private::hudActive = true;
        HudDisplay TimelineViewport::Private::hud = HudDisplay::kNone;
        image::Tags TimelineViewport::Private::tagData;
        short TimelineViewport::Private::ghostNext = 5;
        short TimelineViewport::Private::ghostPrevious = 5;

        void TimelineViewport::_init()
        {
            TLRENDER_P();

            auto settings = App::app->settings();

            timeline::BackgroundOptions backgroundOptions;
            backgroundOptions.type = static_cast<timeline::Background>(
                settings->getValue<int>("Background/Type"));

            Fl_Color color;
            int size = settings->getValue<int>("Background/CheckersSize");
            backgroundOptions.checkersSize = math::Size2i(size, size);

            color = settings->getValue<int>("Background/color0");
            backgroundOptions.color0 = from_fltk_color(color);

            color = settings->getValue<int>("Background/color1");
            backgroundOptions.color1 = from_fltk_color(color);

            p.backgroundOptions =
                observer::Value<timeline::BackgroundOptions>::create(
                    backgroundOptions);
        }

        TimelineViewport::~TimelineViewport()
        {
            _unmapBuffer();
        }

        void TimelineViewport::main(ViewerUI* m) noexcept
        {
            TLRENDER_P();
            p.ui = m;
        }

        //
        const std::vector<tl::timeline::VideoFrame>&
        TimelineViewport::getVideoFrame() const noexcept
        {
            return _p->videoData;
        }

        namespace
        {
            //! Keep the selection pointing at the shape that is live in the
            //! annotation.
            void remapSelection(std::shared_ptr<draw::Shape>& selected,
                                const draw::Annotation::Swap& swap)
            {
                if (!selected || !swap.from || selected != swap.from)
                    return;

                if (swap.to)
                {
                    selected = swap.to;
                }
                else
                {
                    selected.reset();      // the selected shape was removed
                }
            }
        }

        void TimelineViewport::undo()
        {
            TLRENDER_P();

            if (!p.player)
                return;

            const auto swap = p.player->undoAnnotation();
            remapSelection(p.selectedShape, swap);

#ifdef MRV2_NETWORK
            tcp->pushMessage("undo", 0);
#endif

            p.ui->uiTimeline->redraw();
            redrawWindows();

            updateUndoRedoButtons();
        }

        void TimelineViewport::redo()
        {
            TLRENDER_P();

            if (!p.player)
                return;

            const auto swap = p.player->redoAnnotation();
            remapSelection(p.selectedShape, swap);

#ifdef MRV2_NETWORK
            tcp->pushMessage("redo", 0);
#endif

            p.ui->uiTimeline->redraw();
            redrawWindows();

            updateUndoRedoButtons();
        }

        timeline::EditMode TimelineViewport::getEditMode() noexcept
        {
            return _p->editMode;
        }

        void TimelineViewport::setEditMode(const timeline::EditMode& mode) noexcept
        {
            TLRENDER_P();

            if (mode == p.editMode)
                return;

            p.editMode = mode;

            p.ui->uiSelect->value(0);
            // p.ui->uiFill->value(0);
            p.ui->uiMove->value(0);
            p.ui->uiRipple->value(0);
            p.ui->uiRoll->value(0);
            p.ui->uiSlice->value(0);
            p.ui->uiSlide->value(0);
            p.ui->uiSlip->value(0);
            p.ui->uiTrim->value(0);

            if (!feature_needs_edit_or_later())
            {
                p.ui->uiMove->value(1);
                return;
            }


            switch(mode)
            {
            case timeline::EditMode::Count:
            case timeline::EditMode::kNone:
                p.ui->uiEditStatus->copy_label(_("None"));
                break;
            case timeline::EditMode::Fill:
                // p.ui->uiFill->value(1);
                p.ui->uiEditStatus->copy_label(_("Fill"));
                break;
            case timeline::EditMode::Insert:
                // p.ui->uiInsert->value(1);
                p.ui->uiEditStatus->copy_label(_("Insert"));
                break;
            case timeline::EditMode::Select:
                p.ui->uiSelect->value(1);
                p.ui->uiEditStatus->copy_label(_("Select"));
                break;
            case timeline::EditMode::Move:
                p.ui->uiMove->value(1);
                p.ui->uiEditStatus->copy_label(_("Move"));
                break;
            case timeline::EditMode::Overwrite:
                // p.ui->uiOverwrite->value(1);
                p.ui->uiEditStatus->copy_label(_("Overwrite"));
                break;
            case timeline::EditMode::Trim:
                p.ui->uiTrim->value(1);
                p.ui->uiEditStatus->copy_label(_("Trim"));
                break;
            case timeline::EditMode::Slice:
                p.ui->uiSlice->value(1);
                p.ui->uiEditStatus->copy_label(_("Slice"));
                break;
            case timeline::EditMode::Slip:
                p.ui->uiSlip->value(1);
                p.ui->uiEditStatus->copy_label(_("Slip"));
                break;
            case timeline::EditMode::Slide:
                p.ui->uiSlide->value(1);
                p.ui->uiEditStatus->copy_label(_("Slide"));
                break;
            case timeline::EditMode::Ripple:
                p.ui->uiRipple->value(1);
                p.ui->uiEditStatus->copy_label(_("Ripple"));
                break;
            case timeline::EditMode::Roll:
                p.ui->uiRoll->value(1);
                p.ui->uiEditStatus->copy_label(_("Roll"));
                break;
            }

            p.ui->uiTimeline->setEditMode(mode);

#ifdef MRV2_NETWORK
            nlohmann::json msg;
            msg["command"] = "setEditMode";
            msg["value"] = mode;
            tcp->pushMessage(msg);
#endif
        }

        ActionMode TimelineViewport::getActionMode() noexcept
        {
            return _p->actionMode;
        }

        void TimelineViewport::setActionMode(const ActionMode& mode) noexcept
        {
            TLRENDER_P();

            // If switching tool or clicking twice on voice over annotation,
            // turn off voice over annotation recording or playing
#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
            if (currentVoiceOver)
            {
                switch(currentVoiceOver->getStatus())
                {
                case voice::RecordStatus::Recording:
                    _stopVoiceRecording(currentVoiceOver);
                    break;
                case voice::RecordStatus::Playing:
                    _stopVoicePlaying(currentVoiceOver);
                    break;
                default:
                    break;
                }
            }
#endif

            if (mode == p.actionMode)
                return;

            if (mode != ActionMode::kSelection)
            {
                math::Box2i area;
                area.min.x = -1; // disable area selection.
                setSelectionArea(area);
            }

            p.selectedShape.reset();

            if (p.actionMode == ActionMode::kText && mode != ActionMode::kText)
            {
                acceptMultilineInput();
            }

            p.actionMode = mode;

            _updateActionMode(mode);
        }

        void TimelineViewport::_updateActionMode(const ActionMode mode)
        {
            TLRENDER_P();

            //! Turn off all buttons
            p.ui->uiScrub->value(0);
            p.ui->uiSelection->value(0);
            p.ui->uiManipulator->value(0);
            p.ui->uiDraw->value(0);
            p.ui->uiErase->value(0);
            p.ui->uiPolygon->bind_image(MRV2_LOAD_SVG(Polygon));
            p.ui->uiPolygon->value(0);
            p.ui->uiCircle->bind_image(MRV2_LOAD_SVG(Circle));
            p.ui->uiCircle->value(0);
            p.ui->uiRectangle->bind_image(MRV2_LOAD_SVG(Rectangle));
            p.ui->uiRectangle->value(0);
            p.ui->uiArrow->value(0);
            p.ui->uiText->value(0);
            p.ui->uiVoice->value(0);
            p.ui->uiLink->value(0);

            switch (mode)
            {
            default:
            case ActionMode::kScrub:
                p.ui->uiScrub->value(1);
                p.ui->uiStatus->copy_label(_("Scrub"));
                break;
            case ActionMode::kSelection:
                p.ui->uiSelection->value(1);
                p.ui->uiStatus->copy_label(_("Selection"));
                break;
            case ActionMode::kManipulator:
                p.ui->uiManipulator->value(1);
                p.ui->uiStatus->copy_label(_("Manipulate"));
                break;
            case ActionMode::kDraw:
                p.ui->uiDraw->value(1);
                p.ui->uiStatus->copy_label(_("Draw"));
                break;
            case ActionMode::kErase:
                p.ui->uiErase->value(1);
                p.ui->uiStatus->copy_label(_("Erase"));
                break;
            case ActionMode::kCircle:
                p.ui->uiCircle->value(1);
                p.ui->uiCircle->bind_image(MRV2_LOAD_SVG(OutlineCircle));
                p.ui->uiStatus->copy_label(_("Circle"));
                break;
            case ActionMode::kFilledCircle:
                p.ui->uiCircle->value(1);
                p.ui->uiCircle->bind_image(MRV2_LOAD_SVG(FilledCircle));
                p.ui->uiStatus->copy_label(_("Filled Circle"));
                break;
            case ActionMode::kRectangle:
                p.ui->uiRectangle->value(1);
                p.ui->uiRectangle->bind_image(MRV2_LOAD_SVG(OutlineRectangle));
                p.ui->uiStatus->copy_label(_("Rectangle"));
                break;
            case ActionMode::kFilledRectangle:
                p.ui->uiRectangle->value(1);
                p.ui->uiRectangle->bind_image(MRV2_LOAD_SVG(FilledRectangle));
                p.ui->uiStatus->copy_label(_("Filled Rectangle"));
                break;
            case ActionMode::kArrow:
                p.ui->uiArrow->value(1);
                p.ui->uiStatus->copy_label(_("Arrow"));
                break;
            case ActionMode::kText:
                p.ui->uiText->value(1);
                p.ui->uiStatus->copy_label(_("Text"));
                break;
            case ActionMode::kVoice:
                if (!mrv::feature_needs_pro_or_later())
                {
                    p.actionMode = ActionMode::kScrub;
                    p.ui->uiScrub->value(1);
                    return;
                }
                p.ui->uiVoice->value(1);
                p.ui->uiStatus->copy_label(_("Voice"));
                break;
            case ActionMode::kRotate:
                if (!mrv::feature_needs_solo_or_later())
                {
                    p.actionMode = ActionMode::kScrub;
                    p.ui->uiScrub->value(1);
                    return;
                }
                p.ui->uiStatus->copy_label(_("Rotate"));
                break;
            case ActionMode::kPolygon:
                p.ui->uiPolygon->value(1);
                p.ui->uiPolygon->bind_image(MRV2_LOAD_SVG(OutlinePolygon));
                p.ui->uiStatus->copy_label(_("Polygon"));
                break;
            case ActionMode::kFilledPolygon:
                p.ui->uiPolygon->value(1);
                p.ui->uiPolygon->bind_image(MRV2_LOAD_SVG(FilledPolygon));
                p.ui->uiStatus->copy_label(_("Filled Polygon"));
                break;
            case ActionMode::kLink:
                if (!mrv::feature_needs_pro_or_later())
                {
                    p.actionMode = ActionMode::kScrub;
                    p.ui->uiScrub->value(1);
                    return;
                }
                p.ui->uiLink->value(1);
                p.ui->uiStatus->copy_label(_("Link"));
                break;
            }

            _updateCursor();

            // We refresh the window to clear the OpenGL drawing cursor
            redraw();
        }

        void TimelineViewport::set_cursor(Fl_Cursor n) const noexcept
        {
            TLRENDER_P();

            if (n == p.lastCursor)
                return;

#ifdef OPENGL_BACKEND
            if (top_window())
                top_window()->cursor(n);
#endif

#ifdef VULKAN_BACKEND
#   ifdef _WIN32
            if (top_window())
            {
                if (n == FL_CURSOR_CROSS)
                {
                    static std::unique_ptr<Fl_PNG_Image> rgba_cross {
                        load_png("crosshair.png")
                    };
                    top_window()->cursor(rgba_cross.get(), 16, 16);
                }
                else if (n == FL_CURSOR_INSERT)
                {
                    static std::unique_ptr<Fl_PNG_Image> rgba_insert {
                        load_png("textcursor.png")
                    };
                    top_window()->cursor(rgba_insert.get(), 16, 16);
                }
                else
                {
                    top_window()->cursor(n);
                }
            }
#   else
            if (top_window())
                top_window()->cursor(n);
#   endif
#endif
            p.lastCursor = n;
        }

        //
        // When scrubbing, the user might keep the mouse button pressed and stop
        // dragging when the scrubbing (playback) is done with audio.  This timeout
        // checks if no event has happened in an elapsed time and if so, stops
        // the playback.
        //
        void TimelineViewport::stopPlaybackWhileScrubbing() noexcept
        {
            TLRENDER_P();

            const auto player = p.player;
            if (!player)
                return;

            const auto& t = player->currentTime();

            if (player->playback() == timeline::Playback::Stop)
                return;

            const auto time = std::chrono::high_resolution_clock::now();

            const auto elapsedTime =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    time - p.lastScrubTime)
                .count();

            // We do not check the rate exactly as the timeout may trigger a tad
            // early.
            const double fuzzFactor = t.rate() * 0.5;
            const double rate = t.rate() + fuzzFactor;

            if (elapsedTime >= rate && p.isScrubbing)
            {
                player->setPlayback(timeline::Playback::Stop);
                return;
            }

            if (!p.isScrubbing)
                return;

            Fl::repeat_timeout(
                1.0 / t.rate(),
                (Fl_Timeout_Handler)stop_playback_while_scrubbing_cb, this);
        }

        void TimelineViewport::_scrub(float dx) noexcept
        {
            TLRENDER_P();

            const auto player = p.player;
            if (!player)
                return;

            const auto t = player->currentTime();
            auto time = t + OTIO_NS::RationalTime(dx, t.rate());

            // Stop at end/beginning if not looping.
            int behavior = p.ui->uiPrefs->ScrubbingLoopMode->value();
            const auto range = player->inOutRange();
            const auto loop = player->loop();
            if ((behavior == kScrubLoopButton &&
                 loop == timeline::Loop::Once) ||
                behavior == kScrubLoopInactive)
            {
                if (time <= range.start_time())
                    time = range.start_time();
                else if (time >= range.end_time_inclusive())
                    time = range.end_time_inclusive();
                player->seek(time);
                return;
            }

            const auto info = player->ioInfo();
            bool isMuted = player->isMuted();
            if (!info.audio.isValid())
                isMuted = true;

            if (!isMuted && p.ui->uiPrefs->ScrubAutoPlay->value())
            {
                if (player->playback() == timeline::Playback::Stop)
                {
                    Fl::add_timeout(
                        1.0 / t.rate(),
                        (Fl_Timeout_Handler)stop_playback_while_scrubbing_cb, this);
                }

                p.lastScrubTime = std::chrono::high_resolution_clock::now();

                if (dx > 0)
                {
                    player->setPlayback(timeline::Playback::Forward);
                }
                else
                {
                    player->setPlayback(timeline::Playback::Reverse);
                }
            }

            player->seek(time);
        }

        void TimelineViewport::scrub(float multiplier) noexcept
        {
            TLRENDER_P();

            if (!p.player)
                return;

            const int X = Fl::event_x() * pixels_per_unit();
            const float scale = p.ui->uiPrefs->ScrubbingSensitivity->value() * multiplier;
            float dx = (X - p.mousePress.x) / scale;

            if (std::abs(dx) >= 1.0F)
            {
                _scrub(dx);
                p.mousePress.x = X;
            }
        }

        void TimelineViewport::updatePlaybackButtons() noexcept
        {
            TLRENDER_P();

            // stop recording or playing of any voice over.
            _stopVoiceRecording();
            _stopVoicePlaying();

            // Clear frame times for drop frame stats.
            p.frameTimes.clear();

#ifdef __EMSCRIPTEN__
            auto c = p.ui;
#else
            TimelineClass* c = p.ui->uiTimeWindow;
#endif
            if (!p.player)
            {
                c->uiPlayForwards->color(FL_BACKGROUND_COLOR);
                c->uiPlayBackwards->color(FL_BACKGROUND_COLOR);
                c->uiStop->color(FL_BACKGROUND_COLOR);
                c->uiPlayForwards->redraw();
                c->uiPlayBackwards->redraw();
                c->uiStop->redraw();
                p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
                return;
            }

            bool isNDI = file::isTemporaryNDI(p.player->path());
            if (isNDI)
            {
                c->uiFrame->deactivate();
                c->uiStartFrame->deactivate();
                c->uiEndFrame->deactivate();
                c->uiStartButton->deactivate();
                c->uiEndButton->deactivate();

                c->uiLoopMode->deactivate();

                c->uiPlayEnd->deactivate();
                c->uiPlayStart->deactivate();
                c->uiPlayBackwards->deactivate();
                c->uiStepForwards->deactivate();
                c->uiStepBackwards->deactivate();

                c->uiFPS->deactivate();
                c->fpsDefaults->deactivate();
            }
            else
            {
                c->uiFrame->activate();

                c->uiStartFrame->activate();
                c->uiEndFrame->activate();
                c->uiStartButton->activate();
                c->uiEndButton->activate();

                c->uiLoopMode->activate();

                c->uiPlayEnd->activate();
                c->uiPlayStart->activate();
                c->uiPlayBackwards->activate();
                c->uiStepForwards->activate();
                c->uiStepBackwards->activate();

                c->uiFPS->activate();
                c->fpsDefaults->activate();
            }

            c->uiPlayForwards->color(FL_BACKGROUND_COLOR);
            c->uiPlayBackwards->color(FL_BACKGROUND_COLOR);
            c->uiStop->color(FL_BACKGROUND_COLOR);
            Fl_Color color = 14;  // a nice FL_CYAN
            switch (p.player->playback())
            {
            case timeline::Playback::Forward:
                p.startTime = std::chrono::high_resolution_clock::now();
                c->uiPlayForwards->color(color);
                break;
            case timeline::Playback::Reverse:
                p.startTime = std::chrono::high_resolution_clock::now();
                c->uiPlayBackwards->color(color);
                break;
            default:
            case timeline::Playback::Stop:
                _updateCursor();
                c->uiStop->color(color);
                redrawWindows(); // to refresh FPS if set
                break;
            }

            c->uiPlayForwards->redraw();
            c->uiPlayBackwards->redraw();
            c->uiStop->redraw();

            p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
        }

        void TimelineViewport::startFrame() noexcept
        {
            TLRENDER_P();

            p.stats.restart(true);

            if (!p.player)
                return;

            const timeline::Playback playback = p.player->playback();

            p.player->start();

            switch (playback)
            {
            case timeline::Playback::Stop:
            {
                _showPixelBar();
                break;
            }
            default:
                p.player->setPlayback(playback);
            }
            updatePlaybackButtons();
        }

        void TimelineViewport::framePrev() noexcept
        {
            TLRENDER_P();
            p.stats.restart(true);

            if (!p.player)
                return;

            p.player->framePrev();

            _showPixelBar();
            updatePlaybackButtons();
        }

        void TimelineViewport::frameNext() noexcept
        {
            TLRENDER_P();
            p.stats.restart(true);

            if (!p.player)
                return;

            p.player->frameNext();

            _showPixelBar();
            updatePlaybackButtons();
        }

        void TimelineViewport::endFrame() noexcept
        {
            TLRENDER_P();
            p.stats.restart(true);

            if (!p.player)
                return;

            const timeline::Playback playback = p.player->playback();

            p.player->end();

            switch (playback)
            {
            case timeline::Playback::Stop:
            {
                _showPixelBar();
                break;
            }
            default:
                p.player->setPlayback(playback);
            }
            updatePlaybackButtons();
        }

        void TimelineViewport::setPlayback(timeline::Playback value) noexcept
        {
            TLRENDER_P();

            if (!p.player)
                return;

            if (value == timeline::Playback::Stop)
                _showPixelBar();
            else
                _hidePixelBar();

            if (value != timeline::Playback::Stop)
                p.stats.restart(true);

            p.player->setPlayback(value);

            updatePlaybackButtons();
            p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
        }

        void TimelineViewport::playBackwards() noexcept
        {
            setPlayback(timeline::Playback::Reverse);
        }

        void TimelineViewport::stop() noexcept
        {
            setPlayback(timeline::Playback::Stop);
        }

        void TimelineViewport::playForwards() noexcept
        {
            setPlayback(timeline::Playback::Forward);
        }

        void TimelineViewport::togglePlayback() noexcept
        {
            TLRENDER_P();

            if (!p.player)
                return;

            _togglePixelBar();

            p.player->togglePlayback();

            if (p.player->playback() != timeline::Playback::Stop)
                p.stats.restart(true);

            updateUndoRedoButtons();
            updatePlaybackButtons();
            p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
        }

        const area::Info& TimelineViewport::getColorAreaInfo() noexcept
        {
            return _p->colorAreaInfo;
        }

        const timeline::OCIOOptions
        TimelineViewport::getOCIOOptions(unsigned monitorId) const noexcept
        {
            TLRENDER_P();
            if (monitorId >= p.monitorOCIOOptions.size())
            {
                return timeline::OCIOOptions();
            }
            else
            {
                return p.monitorOCIOOptions[monitorId];
            }
        }

        const timeline::OCIOOptions
        TimelineViewport::getOCIOOptions() const noexcept
        {
            return _p->ocioOptions;
        }

        const timeline::BackgroundOptions
        TimelineViewport::getBackgroundOptions() const noexcept
        {
            return _p->backgroundOptions->get();
        }

        std::shared_ptr<observer::IValue<timeline::BackgroundOptions> >
        TimelineViewport::observeBackgroundOptions() const
        {
            return _p->backgroundOptions;
        }

        void TimelineViewport::setBackgroundOptions(
            const timeline::BackgroundOptions& value)
        {
            auto settings = App::app->settings();
            _p->backgroundOptions->setIfChanged(value);
        }

        void TimelineViewport::setOCIOOptions(
            const unsigned monitorId, const timeline::OCIOOptions& value) noexcept
        {
            TLRENDER_P();

            if (monitorId >= Fl::screen_count())
                return;

            unsigned num = p.monitorOCIOOptions.size();
            if (monitorId >= num)
            {
                p.monitorOCIOOptions.resize(monitorId + 1);
                for (unsigned i = num; i < monitorId; ++i)
                    p.monitorOCIOOptions[monitorId] = p.ocioOptions;
            }

            p.monitorOCIOOptions[monitorId] = value;
            p.previous_screen = -1;
            redrawWindows();

            p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
        }

        void TimelineViewport::setOCIOOptions(
            const timeline::OCIOOptions& value) noexcept
        {
            TLRENDER_P();

            if (value == p.ocioOptions)
                return;

            p.ocioOptions = value;
            p.previous_screen = -1;

            if (p.ui->uiSecondary && p.ui->uiSecondary->viewport())
            {
                MyViewport* view = p.ui->uiSecondary->viewport();
                view->setOCIOOptions(value);
            }

            auto display = p.ui->uiTimeline->getDisplayOptions();
            display.ocio = value;
            display.ocioNotOnVideos = p.ui->uiPrefs->uiOCIONotOnVideos->value();
            p.ui->uiTimeline->setDisplayOptions(display);
            p.ui->uiTimeline->redraw(); // to refresh thumbnail

#ifdef MRV2_NETWORK
            const auto outputDevice = App::app->outputDevice();
            if (outputDevice)
                outputDevice->setOCIOOptions(value);

            Message msg;
            msg["command"] = "setOCIOOptions";
            msg["value"] = value;
            tcp->pushMessage(msg);
#endif

            p.ui->uiMain->fill_menu(p.ui->uiMenuBar);

            redrawWindows();
        }

        timeline::LUTOptions& TimelineViewport::lutOptions() noexcept
        {
            return _p->lutOptions;
        }

        void
        TimelineViewport::setLUTOptions(const timeline::LUTOptions& value) noexcept
        {
            TLRENDER_P();
            if (value == p.lutOptions)
                return;
            p.lutOptions = value;

#ifdef TLRENDER_OCIO
            auto display = p.ui->uiTimeline->getDisplayOptions();
            display.lut = value;
            display.ocioNotOnVideos = p.ui->uiPrefs->uiOCIONotOnVideos->value();
            p.ui->uiTimeline->setDisplayOptions(display);
            p.ui->uiTimeline->redraw(); // to refresh thumbnail
#endif

#ifdef MRV2_NETWORK
            const auto outputDevice = App::app->outputDevice();
            if (outputDevice)
                outputDevice->setLUTOptions(value);
#endif

            redraw();
        }

        void TimelineViewport::setImageOptions(
            const std::vector<timeline::ImageOptions>& value) noexcept
        {
            TLRENDER_P();
            if (value == p.imageOptions)
                return;
            p.imageOptions = value;
            redraw();
        }

        void TimelineViewport::setDisplayOptions(
            const std::vector<timeline::DisplayOptions>& value) noexcept
        {
            TLRENDER_P();

            if (value == p.displayOptions)
                return;

            p.displayOptions = value;

            updateDisplayOptions();


            if (p.displayOptions.empty())
                return;

            const auto& d = p.displayOptions[0];
            App::app->setDisplayOptions(d);

            if (d.hdrInfo == timeline::HDRInformation::Inactive)
            {
                p.hdrOptions.tonemap = true;
                p.hdrOptions.hdrData = image::nameToPrimaries("BT709");
            }
            else
            {
                _getHDR();
            }

            redraw();
        }

        void TimelineViewport::setCompareOptions(
            const timeline::CompareOptions& value) noexcept
        {
            TLRENDER_P();
            if (value == p.compareOptions)
                return;

            p.compareOptions = value;

            redraw();
        }

        void
        TimelineViewport::setStereo3DOptions(const Stereo3DOptions& value) noexcept
        {
            TLRENDER_P();
            if (value == p.stereo3DOptions)
                return;
            p.stereo3DOptions = value;
            redraw();
        }

        void
        TimelineViewport::setHDROptions(const timeline::HDROptions& value) noexcept
        {
            TLRENDER_P();

            // \@note:  we don't just copy p.hdrOptions = value as that would
            //          eliminate p.hdrOptions.hdrData.
            //          Also, the comparison below does not compare hdrData for changes
            //          either.

            if (value == p.hdrOptions)
                return;

            p.hdrOptions.peak_detection = value.peak_detection;
            p.hdrOptions.peak_percentile = value.peak_percentile;
            p.hdrOptions.peak_smoothing_period = value.peak_smoothing_period;
            p.hdrOptions.peak_scene_low_limit = value.peak_scene_low_limit;
            p.hdrOptions.peak_scene_high_limit = value.peak_scene_high_limit;

            p.hdrOptions.exportMode = value.exportMode;
            p.hdrOptions.algorithm = value.algorithm;
            p.hdrOptions.gamutMapping = value.gamutMapping;
            redrawWindows();
        }

        const timeline::HDROptions& TimelineViewport::getHDROptions() const noexcept
        {
            return _p->hdrOptions;
        }

        void TimelineViewport::setToneMapping(const bool value) noexcept
        {
            TLRENDER_P();

            if (p.tonemap == value)
                return;

            p.tonemap = value;
            _getHDR();
            redrawWindows();
        }

        void TimelineViewport::setTimelinePlayer(TimelinePlayer* player) noexcept
        {
            TLRENDER_P();

            if (p.player == player)
                return;

            p.player = player;

            updateVideoLayers();

            p.videoDataObserver.reset();

            if (player)
            {
                p.videoDataObserver =
                    observer::ListObserver<timeline::VideoFrame>::create(
                        p.player->player()->observeCurrentVideo(),
                        [this](const std::vector<timeline::VideoFrame>& value)
                            { currentVideoCallback(value); },
                        observer::CallbackAction::Trigger);
                        // observer::CallbackAction::Suppress);

                // needed for refreshing secondary viewport when stopped.
                p.videoData = player->currentVideo();

                p.switchClip = true;
            }
            else
            {
                p.videoData.clear();
            }

            if (p.ui->uiSecondary && p.ui->uiSecondary->viewport())
            {
                p.ui->uiSecondary->viewport()->setTimelinePlayer(player);
            }

            refreshWindows(); // needed We need to refresh, as the new
            // video data may have different sizes.
        }

        mrv::TimelinePlayer* TimelineViewport::getTimelinePlayer() const noexcept
        {
            return _p->player;
        }

        const math::Vector2i& TimelineViewport::viewPos() const noexcept
        {
            return _p->viewPos;
        }

        float TimelineViewport::viewZoom() const noexcept
        {
            return _p->viewZoom;
        }

        void TimelineViewport::setFrameView(bool value) noexcept
        {
            TLRENDER_P();

            if (p.frameView == value)
                return;

            p.frameView = value;
            _updateDevices();
        }

        void TimelineViewport::setResizeWindow(bool active) noexcept
        {
            _p->resizeWindow = active;
        }

        bool TimelineViewport::hasFrameView() const noexcept
        {
            return _p->frameView;
        }

        bool TimelineViewport::getSafeAreas() const noexcept
        {
            return _p->safeAreas;
        }

        bool TimelineViewport::getDataWindow() const noexcept
        {
            return _p->dataWindow;
        }

        bool TimelineViewport::getDisplayWindow() const noexcept
        {
            return _p->displayWindow;
        }

        bool TimelineViewport::getIgnoreDisplayWindow() const noexcept
        {
            return _p->ignoreDisplayWindow;
        }

        float TimelineViewport::getPixelAspectRatio() const noexcept
        {
            return _p->pixelAspectRatio;
        }

        void TimelineViewport::setSafeAreas(bool value) noexcept
        {
            if (value == _p->safeAreas)
                return;
            _p->safeAreas = value;
            redrawWindows();
        }

        void TimelineViewport::setDataWindow(bool value) noexcept
        {
            if (value == _p->dataWindow)
                return;
            _p->dataWindow = value;
            redrawWindows();
        }

        void TimelineViewport::setDisplayWindow(bool value) noexcept
        {
            if (value == _p->displayWindow)
                return;
            _p->displayWindow = value;
            redrawWindows();
        }

        void TimelineViewport::setIgnoreDisplayWindow(bool value) noexcept
        {
            if (value == _p->ignoreDisplayWindow)
                return;
            _p->ignoreDisplayWindow = value;
            redrawWindows();
        }

        void TimelineViewport::setPixelAspectRatio(const float value) noexcept
        {
            if (value == _p->pixelAspectRatio)
                return;
            _p->pixelAspectRatio = value;
            redrawWindows();
        }

        //! Return the crop masking
        float TimelineViewport::getMask() const noexcept
        {
            return _p->masking;
        }

        //! Set the crop masking
        void TimelineViewport::setMask(float value) noexcept
        {
            if (value == _p->masking)
                return;
            _p->masking = value;
            redrawWindows();
        }

        bool TimelineViewport::getHudActive() const
        {
            return _p->hudActive;
        }

        void TimelineViewport::setHudActive(const bool active)
        {
            _p->hudActive = active;
            redrawWindows();
        }

        void TimelineViewport::setHudDisplay(const HudDisplay hud)
        {
            _p->hud = hud;
            redrawWindows();
        }

        void TimelineViewport::toggleHudDisplay(const HudDisplay value)
        {
            _p->hud = static_cast<HudDisplay>(
                static_cast<int>(_p->hud) ^ static_cast<int>(value));
            redrawWindows();
        }

        HudDisplay TimelineViewport::getHudDisplay() const noexcept
        {
            return _p->hud;
        }

        void TimelineViewport::_updateCursor() const noexcept
        {
            TLRENDER_P();

            if (p.actionMode == ActionMode::kManipulator)
            {
                set_cursor(FL_CURSOR_ARROW);
            }
            else if (p.actionMode == ActionMode::kScrub ||
                     p.actionMode == ActionMode::kSelection ||
                     p.actionMode == ActionMode::kRotate ||
                     p.actionMode == ActionMode::kVoice ||
                     p.actionMode == ActionMode::kLink)
            {
                set_cursor(FL_CURSOR_CROSS);
            }
            // else if ( p.actionMode == ActionMode::kRotate )
            //     set_cursor( FL_CURSOR_MOVE );
            else if (p.actionMode == ActionMode::kText)
            {
                set_cursor(FL_CURSOR_INSERT);
            }
            else
            {
                // Only hide the cursor if we are NOT on the view widgets.
                auto primary = p.ui->uiView;
                MyViewport* secondary = nullptr;
                if (p.ui->uiSecondary && p.ui->uiSecondary->window()->visible())
                {
                    secondary = p.ui->uiSecondary->viewport();
                }

                Fl_Widget* widget = Fl::belowmouse();
                if (widget != primary && !(secondary && widget == secondary))
                    return;

                if (p.player)
                {
                    set_cursor(FL_CURSOR_NONE);
                }
            }
        }

        void TimelineViewport::_updateDevices() const noexcept
        {
#ifdef MRV2_NETWORK
            TLRENDER_P();
            const auto outputDevice = App::app->outputDevice();
            if (!outputDevice)
                return;

            const auto& viewportSize = getViewportSize();
            float scale = 1.0;
            const math::Size2i& deviceSize = outputDevice->getSize();
            if (viewportSize.isValid() && deviceSize.isValid())
            {
                scale *= deviceSize.w / static_cast<float>(viewportSize.w);
            }
            outputDevice->setView(
                viewportSize, p.viewPos * scale, p.viewZoom * scale, _getRotation(),
                p.frameView);
#endif
        }

        void TimelineViewport::setViewPosAndZoom(
            const math::Vector2i& pos, float zoom) noexcept
        {
            TLRENDER_P();
            if (pos == p.viewPos && zoom == p.viewZoom)
                return;
            p.viewPos = pos;
            p.viewZoom = zoom;
            _updateZoom();
            redraw();

#ifdef MRV2_NETWORK
            bool send = p.ui->uiPrefs->SendPanAndZoom->value();
            if (send)
            {
                nlohmann::json viewport = getViewportSize();
                Message msg;
                msg["command"] = "viewPosAndZoom";
                msg["viewPos"] = p.viewPos;
                msg["zoom"] = p.viewZoom;
                msg["viewport"] = viewport;
                tcp->pushMessage(msg);
            }
#endif
        }

        void TimelineViewport::setViewZoom(
            float zoom, const math::Vector2i& focus) noexcept
        {
            TLRENDER_P();
            math::Vector2i pos;
            pos.x = focus.x + (p.viewPos.x - focus.x) * (zoom / p.viewZoom);
            pos.y = focus.y + (p.viewPos.y - focus.y) * (zoom / p.viewZoom);
            setViewPosAndZoom(pos, zoom);
        }

        void TimelineViewport::frameView() noexcept
        {
            TLRENDER_P();
            _frameView();
            _refresh();
            _updateZoom();
            updateCoords();
        }

        void TimelineViewport::viewZoom1To1() noexcept
        {
            TLRENDER_P();
            const auto viewportSize = _getViewportCenter();
            const auto renderSize = getRenderSize();
            const math::Vector2i c(renderSize.w / 2, renderSize.h / 2);
            p.viewPos.x = viewportSize.x - c.x;
            p.viewPos.y = viewportSize.y - c.y;
            setViewPosAndZoom(p.viewPos, 1.F);
        }

        void TimelineViewport::currentVideoCallback(
            const std::vector<timeline::VideoFrame>& values) noexcept
        {
            TLRENDER_P();

            p.videoData = values;

            // Check to see if we keep area selection.
            if (p.selection.min.x >= 0)
            {
                image::Size videoSize;
                if (!values.empty())
                {
                    if (!values[0].layers.empty())
                    {
                        auto image = values[0].layers[0].image;
                        if (image && image->isValid())
                        {
                            videoSize = image->getSize();
                        }
                        else
                        {
                            image = values[0].layers[0].imageB;
                            if (image && image->isValid())
                            {
                                videoSize = image->getSize();
                            }
                        }
                    }
                }

                // While there is no image (ie. it is still loading), keep the
                // selection and the size it belongs to.
                if (videoSize.isValid() && videoSize != p.videoSize)
                {
                    if (p.selection.min.x >= 0 && p.videoSize.isValid())
                    {
                        setSelectionArea(rescaleSelection(
                            p.selection, p.videoSize, videoSize,
                            getRenderSize()));
                    }
                    p.videoSize = videoSize;
                }
            }

            if (p.resizeWindow)
            {
                if (!p.presentation && !p.fullScreen)
                {
                    resizeWindow();
                }

                const auto& renderSize = getRenderSize();
                if (renderSize.isValid())
                {
                    if (p.frameView)
                        frameView();

                    p.resizeWindow = false;
                }
            }

            if (p.switchClip && !values.empty() && !values[0].layers.empty())
            {
                auto image = values[0].layers[0].image;
                if (image && image->isValid())
                {
                    p.videoSize = image->getSize();
                }
                else
                {
                    image = values[0].layers[0].imageB;
                    if (image && image->isValid())
                    {
                        p.videoSize = image->getSize();
                    }
                }

                if (p.frameView)
                    frameView();

                p.switchClip = false;
                p.stats.restart(true);
            }

            _getTags();

            p.missingFrame = false;
            if (!values.empty() && !values[0].layers.empty())
            {
                const auto& layer = values[0].layers[0];
                p.missingFrame = layer.missing;
                p.lastVideoFrame = values[0];
            }

            if (panel::imageInfoPanel)
            {
                bool imageRefresh = false;
                bool videoRefresh = false;
                bool metadataRefresh = false;
                bool fullRefresh = false;

                // If the file is an image sequence, we refresh the main
                // image information.
                if (!file::isMovie(p.player->path().getExtension()))
                    imageRefresh = true;

                // If timeline is stopped or has a single frame, or we are the
                // beginning, refresh the media info panel completely.
                if (p.player->playback() == timeline::Playback::Stop ||
                    p.player->timeRange().duration().value() == 1.0 ||
                    p.player->inOutRange().start_time() == p.player->currentTime())
                    fullRefresh = true;

                // If timeline has a Data Window (it is an OpenEXR)
                // we also refresh the metadata.
                auto i = p.tagData.find("Data Window");
                if (i != p.tagData.end())
                    metadataRefresh = true;

                const auto& hdr = p.hdrOptions.hdrData;
                bool hasHDR = image::isHDR(hdr);

                if (hasHDR)
                {
                    videoRefresh = true;
                }

                if (fullRefresh)
                {
                    panel::imageInfoPanel->refresh();
                }
                else
                {
                    if (videoRefresh || metadataRefresh)
                        panel::imageInfoPanel->getTags();

                    if (imageRefresh)
                        panel::imageInfoPanel->imageRefresh();
                    if (videoRefresh)
                        panel::imageInfoPanel->videoRefresh();
                    if (metadataRefresh)
                        panel::imageInfoPanel->metadataRefresh();
                }
            }

            redraw();
        }

        bool TimelineViewport::_isPlaybackStopped() const noexcept
        {
            TLRENDER_P();
            bool stopped = false;
            if (p.player)
            {
                const auto player = p.player;
                stopped = (player->playback() == timeline::Playback::Stop) ||
                          player->isStepping();
            }
            return stopped;
        }

        bool TimelineViewport::_isSingleFrame() const noexcept
        {
            TLRENDER_P();

            bool single = false;
            if (p.player)
            {
                // However, if the movie is a single frame long, we need to
                // update it
                if (p.player->inOutRange().duration().to_frames() == 1)
                    single = true;
            }
            return single;
        }

        bool TimelineViewport::_shouldUpdatePixelBar() const noexcept
        {
            TLRENDER_P();
            // Don't update the pixel bar here if we are playing the movie,
            // as we will update it in the draw() routine.
            bool update = _isPlaybackStopped() | _isSingleFrame();
            return update;
        }

        void TimelineViewport::cacheChangedCallback() const noexcept
        {
            if (!_p->ui->uiBottomBar->visible())
                return;

            // This checks whether playback is stopped and if so redraws timeline
            bool update = _shouldUpdatePixelBar();
            if (update)
            {
                _p->ui->uiTimeline->redraw();

                if (getHudActive() && (getHudDisplay() & HudDisplay::kCache))
                {
                    redrawWindows();
                }
            }
        }

        math::Size2i TimelineViewport::getViewportSize() const noexcept
        {
            TimelineViewport* t = const_cast< TimelineViewport* >(this);
            return math::Size2i(t->pixel_w(), t->pixel_h());
        }

        math::Size2i TimelineViewport::getRenderSize() const noexcept
        {
            TLRENDER_P();

            return timeline::getRenderSize(p.compareOptions,
                                           p.displayOptions,
                                           p.videoData);
        }

        float TimelineViewport::getRotation() const noexcept
        {
            return _p->rotation;
        }

        void TimelineViewport::setRotation(float x) noexcept
        {
            TLRENDER_P();

            if (x == p.rotation)
                return;

            p.rotation = x;

            if (hasFrameView())
            {
                _frameView();
            }

            redrawWindows();
            updatePixelBar();
            updateCoords();
        }

        math::Vector2i TimelineViewport::_getViewportCenter() const noexcept
        {
            const auto viewportSize = getViewportSize();
            return math::Vector2i(viewportSize.w / 2, viewportSize.h / 2);
        }

        void TimelineViewport::centerView() noexcept
        {
            TLRENDER_P();
            const auto viewportSize = getViewportSize();
            const auto renderSize = getRenderSize();
            const math::Vector2i c(renderSize.w / 2, renderSize.h / 2);
            math::Vector2i pos;
            pos.x = viewportSize.w / 2.F - c.x * p.viewZoom;
            pos.y = viewportSize.h / 2.F - c.y * p.viewZoom;
            setViewPosAndZoom(pos, p.viewZoom);
            p.mousePos = _getFocus();
            _refresh();
            updateCoords();
        }

        bool TimelineViewport::_isEnvironmentMap() const noexcept
        {
            bool isEnvironment =
                _p->environmentMapOptions.type != EnvironmentMapOptions::kNone;
            return isEnvironment;
        }

        void TimelineViewport::_frameView() noexcept
        {
            TLRENDER_P();
            if (p.environmentMapOptions.type != EnvironmentMapOptions::kNone)
            {
                return;
            }
            const auto viewportSize = getViewportSize();
            const auto renderSize = getRenderSize();
            const float rotation = _getRotation();

            float zoom = 1.0;

            if (rotation == 90.F || rotation == 270.F)
            {
                if (renderSize.w > 0)
                {
                    zoom = viewportSize.h / static_cast<float>(renderSize.w);
                    if (renderSize.h > 0 && zoom * renderSize.h > viewportSize.w)
                    {
                        zoom = viewportSize.w / static_cast<float>(renderSize.h);
                    }
                }
            }
            else
            {
                if (renderSize.h > 0)
                {
                    zoom = viewportSize.h / static_cast<float>(renderSize.h);
                    if (renderSize.w > 0 && zoom * renderSize.w > viewportSize.w)
                    {
                        zoom = viewportSize.w / static_cast<float>(renderSize.w);
                    }
                }
            }

            const math::Vector2i c(renderSize.w / 2, renderSize.h / 2);
            const math::Vector2i viewPos(
                viewportSize.w / 2.F - c.x * zoom,
                viewportSize.h / 2.F - c.y * zoom);
            setViewPosAndZoom(viewPos, zoom);

            p.mousePos = _getFocus();
            _updateDevices();
            redraw();
        }

        void TimelineViewport::resizeWindow() noexcept
        {
            TLRENDER_P();
            auto renderSize = getRenderSize();

            bool use_maximize = false;
            Fl_Double_Window* mw = p.ui->uiMain;
            int screen = mw->screen_num();

            int W = renderSize.w;
            int H = renderSize.h;
            if (!renderSize.isValid())
            {
                W = 320;
                H = 240;
            }

            float aspectRatio = static_cast<float>(W) / H;

            int minX, minY, maxW, maxH, posX, posY;
            PreferencesUI* uiPrefs = p.ui->uiPrefs;
            if (!desktop::Wayland() && uiPrefs->uiWindowFixedPosition->value())
            {
                posX = (int)uiPrefs->uiWindowXPosition->value();
                posY = (int)uiPrefs->uiWindowYPosition->value();
                screen = (int)uiPrefs->uiWindowScreen->value();
            }
            else
            {
                posX = mw->x();
                posY = mw->y();
                screen = -1;
            }

            if (screen >= 0)
            {
                Fl::screen_work_area(minX, minY, maxW, maxH, screen);
            }
            else
            {
                Fl::screen_work_area(minX, minY, maxW, maxH, posX, posY); //, screen);
            }

            int WBars = 0;
            int HBars = 0;
            int TVH = 0;

            // First, make sure the user or window manager did not set an
            // incorrect position
            if (posX < minX)
                posX = minX;

            if (posY < minY)
                posY = minY;

            int decW = mw->decorated_w();
            int decH = mw->decorated_h();

            int dW = decW - mw->w();
            int dH = decH - mw->h();

            maxW -= dW;
            maxH -= dH;

            bool alwaysFrameView = (bool)uiPrefs->AutoFitImage->value();
            p.frameView = alwaysFrameView;
            bool frameView = alwaysFrameView;

#ifndef __EMSCRIPTEN__
            if (uiPrefs->uiWindowFixedSize->value())
            {
                W = (int)uiPrefs->uiWindowXSize->value();
                H = (int)uiPrefs->uiWindowYSize->value();
            }
            else
#endif
            {
                if (p.ui->uiToolsGroup->visible())
                    WBars += p.ui->uiToolsGroup->w();

                if (p.ui->uiDockGroup->visible())
                    WBars += p.ui->uiDockGroup->w();

                // Take into account the different UI bars
                if (p.ui->uiMenuGroup->visible())
                    HBars += p.ui->uiMenuGroup->h();

                if (p.ui->uiTopBar->visible())
                    HBars += p.ui->uiTopBar->h();

                if (p.ui->uiPixelBar->visible())
                    HBars += p.ui->uiPixelBar->h();

                if (p.ui->uiBottomBar->visible())
                {
                    HBars += p.ui->uiBottomBar->h();
                }

                if (p.ui->uiStatusGroup->visible())
                    HBars += p.ui->uiStatusGroup->h();

                if (p.ui->uiBottomBar->visible())
                {
                    TVH = calculate_edit_viewport_size(p.ui);
                    HBars += TVH;
                }

                // Try to adjust sizing first, keeping the pos the same.
                if (aspectRatio > 1)
                {
                    if (posY + H > minY + maxH)
                    {
                        frameView = true;
                        float pct = static_cast<float>(maxH - HBars) / renderSize.h;
                        renderSize.h = maxH - HBars + dH;
                        renderSize.w *= pct;
                    }
                }
                else
                {
                    if (posX + W + WBars > minX + maxW)
                    {
                        frameView = true;

                        float pct = static_cast<float>(maxW - WBars) / renderSize.w;
                        renderSize.w = maxW - WBars + dW;
                        renderSize.h *= pct;
                    }
                }
                // Add the bars to the render size to calculate potential window
                // size.
                W = renderSize.w + WBars;
                H = renderSize.h + HBars;
            }

            // First, try by
            if (posY + H > minY + maxH)
            {
                frameView = true;
                posY = minY + dH; // dH is needed here!
            }

            if (posX + W > minX + maxW)
            {
                frameView = true;
                posX = minX + dW / 2; // dW / 2 is needed here!
            }

            // Finally, if we are still failing, position the viewer at
            // minX, minY with maxW and maxH.
            if (posY + H > minY + maxH)
            {
                frameView = true;
                posY = minY + dH; // dH is needed here!
                H = maxH - posY;
                use_maximize = true;
            }

            if (posX + W > minX + maxW)
            {
                frameView = true;
                posX = minX + dW / 2; // dW / 2 is needed here!
                W = maxW;
                use_maximize = true;
            }

            int minW = 690;
            int minH = 602;
            mw->get_size_range(&minW, &minH);

            // Make sure that we are not less than the minimum window
            // sizes, in case the user loaded a very tiny image.
            if (W < minW)
            {
                frameView = true;
                W = minW;
            }

            if (H < minH)
            {
                frameView = true;
                H = minH;
            }

            // We use mw->maximize() as FLTK cannot give us real
            // screen_work_area coordinates.  Work area of two monitors is wrong
            // on X11 and Wayland does not give areas at all.
            if (use_maximize && !p.presentation && p.resizeWindow)
            {
                mw->maximize();
            }
            else
            {
                if (screen >= 0)
                {
                    mw->screen_num(screen);
                }
                mw->resize(posX, posY, W, H);
            }

#ifndef __EMSCRIPTEN__
            if (desktop::Wayland())
            {
                // On Wayland, we wait 500 milliseconds to account for
                // the main Window's animation on resizing.
                // Otherwise when hiding the timeline, it would appear
                // floating in space.
                if (use_maximize ||
                    (!uiPrefs->Timeline->value() &&
                     (W > minW || H > minH)))
                {
                    wait::milliseconds(500);
                }
            }

            if (frameView)
            {
                mw->wait_for_expose();
                _frameView();
            }

            set_edit_mode_cb(editMode, p.ui);

            // We need to adjust dock group too.  These lines are needed.
            auto viewGroup = p.ui->uiViewGroup;
            auto dockGroup = p.ui->uiDockGroup;
            viewGroup->fixed(dockGroup, dockGroup->w());
            const int X = viewGroup->x() + viewGroup->w() - dockGroup->w();
            dockGroup->position(X, dockGroup->y());
#endif
        }

        math::Vector2i TimelineViewport::_getFocus() const noexcept
        {
            return _getFocus(_p->event_x, _p->event_y);
        }

        math::Vector2f TimelineViewport::_getFocusf() const noexcept
        {
            return _getFocusf(_p->event_x, _p->event_y);
        }

        math::Vector2f TimelineViewport::_getRasterf(int X, int Y) const noexcept
        {
            const auto& pm = _pixelMatrix();
            math::Vector3f pos(X, Y, 1.F);
            pos = pm * pos;
            return math::Vector2f(pos.x, pos.y);
        }

        math::Vector2f TimelineViewport::_getRasterf() const noexcept
        {
            return _getRasterf(_p->mousePos.x, _p->mousePos.y);
        }

        math::Vector2i TimelineViewport::_getRaster() const noexcept
        {
            const auto& pos = _getRasterf(_p->mousePos.x, _p->mousePos.y);
            return math::Vector2i(pos.x, pos.y);
        }

        void TimelineViewport::_updateZoom() const noexcept
        {
            TLRENDER_P();
            char label[12];
            if (p.viewZoom >= 1.0f)
                snprintf(label, 12, "x%.2g", p.viewZoom);
            else
                snprintf(label, 12, "1/%.3g", 1.0f / p.viewZoom);
#ifdef __EMSCRIPTEN__
            auto c = _p->ui;
#else
            PixelToolBarClass* c = _p->ui->uiPixelWindow;
#endif
            c->uiZoom->copy_label(label);
        }

        void TimelineViewport::updateCoords() const noexcept
        {
            TLRENDER_P();
            char buf[40];

            math::Vector2i pos;
            if (p.environmentMapOptions.type == EnvironmentMapOptions::kNone)
            {
                p.mousePos = _getFocus();
                pos = _getRaster();

                // If we have Mirror X or Mirror Y on, flip the coordinates
                const auto o = App::app->displayOptions();
                TimelineViewport* self = const_cast< TimelineViewport* >(this);
                const float devicePixelRatio = self->pixels_per_unit();
                const auto& renderSize = getRenderSize();
                if (renderSize.isValid())
                {
                    bool mirrorY = o.mirror.y;
                    if (o.mirror.x)
                        pos.x = (renderSize.w - 1 - pos.x) * devicePixelRatio;
#ifdef VULKAN_BACKEND
                    mirrorY = !mirrorY;
#endif
                    if (mirrorY)
                        pos.y = (renderSize.h - 1 - pos.y) * devicePixelRatio;
                }
                else
                {
                    pos.x = pos.y = 0;
                }
            }
            else
            {
                pos.x = Fl::event_x();
                pos.y = Fl::event_y();
            }

            snprintf(buf, 40, "%5d, %5d", pos.x, pos.y);
#ifdef __EMSCRIPTEN__
            auto c = _p->ui;
#else
            PixelToolBarClass* c = _p->ui->uiPixelWindow;
#endif
            c->uiCoord->value(buf);
        }

        void TimelineViewport::updateSelectedShape()
        {
            TLRENDER_P();

            if (!p.selectedShape)
                return;

            float pen_size = _getPenSize();
            p.selectedShape->pen_size = pen_size;

            uint8_t r, g, b;
            SettingsObject* settings = p.ui->app->settings();
            uint32_t fltk_color = p.ui->uiPenColor->color();

            Fl::get_color((Fl_Color)fltk_color, r, g, b);
            float alpha = p.ui->uiPenOpacity->value();
            const image::Color4f color(
                r / 255.F, g / 255.F, b / 255.F, alpha);

            p.selectedShape->color = color;
            redrawWindows();
        }

        //! Set the Annotation previous ghost frames.
        void TimelineViewport::setGhostPrevious(int x)
        {
            _p->ghostPrevious = x;
        }

        //! Set the Annotation previous ghost frames.
        void TimelineViewport::setGhostNext(int x)
        {
            _p->ghostNext = x;
        }

        //! Set the Annotation previous ghost frames.
        void TimelineViewport::setMissingFrameType(tl::io::MissingFrames x)
        {
            _p->missingFrameType = x;
        }

        void TimelineViewport::_updatePixelBar(const image::Color4f& in) const noexcept
        {
            TLRENDER_P();

            image::Color4f rgba = in;
            image::Color4f rgba_display = rgba;

#ifdef __EMSCRIPTEN__
            auto c = _p->ui;
#else
            PixelToolBarClass* c = _p->ui->uiPixelWindow;
#endif
            switch(c->uiPixelValue->value())
            {
            case PixelValue::kLinear:
                rgba_display = _pq_to_linear(rgba);
                break;
            case PixelValue::kNits:
                rgba_display = _pq_to_nits(rgba);
                break;
            default:
                break;
            }

            char buf[24];
            switch (c->uiAColorType->value())
            {
            case kRGBA_Float:
                c->uiPixelR->value(float_printf(buf, rgba_display.r));
                c->uiPixelG->value(float_printf(buf, rgba_display.g));
                c->uiPixelB->value(float_printf(buf, rgba_display.b));
                c->uiPixelA->value(float_printf(buf, rgba_display.a));
                break;
            case kRGBA_Hex:
                c->uiPixelR->value(hex_printf(buf, rgba_display.r));
                c->uiPixelG->value(hex_printf(buf, rgba_display.g));
                c->uiPixelB->value(hex_printf(buf, rgba_display.b));
                c->uiPixelA->value(hex_printf(buf, rgba_display.a));
                break;
            case kRGBA_Decimal:
                c->uiPixelR->value(dec_printf(buf, rgba_display.r));
                c->uiPixelG->value(dec_printf(buf, rgba_display.g));
                c->uiPixelB->value(dec_printf(buf, rgba_display.b));
                c->uiPixelA->value(dec_printf(buf, rgba_display.a));
                break;
            }

            if (rgba.r > 1.0f)
                rgba.r = 1.0f;
            else if (rgba.r < 0.0f)
                rgba.r = 0.0f;
            if (rgba.g > 1.0f)
                rgba.g = 1.0f;
            else if (rgba.g < 0.0f)
                rgba.g = 0.0f;
            if (rgba.b > 1.0f)
                rgba.b = 1.0f;
            else if (rgba.b < 0.0f)
                rgba.b = 0.0f;

            uint8_t col[3];
            col[0] = uint8_t(rgba.r * 255.f);
            col[1] = uint8_t(rgba.g * 255.f);
            col[2] = uint8_t(rgba.b * 255.f);

            Fl_Color fltk_color(fl_rgb_color(col[0], col[1], col[2]));

            // In fltk color lookup? (0 != Fl_BLACK)
            if (fltk_color == 0)
                c->uiPixelView->color(FL_BLACK);
            else
                c->uiPixelView->color(fltk_color);
            c->uiPixelView->redraw();

            image::Color4f hsv;

            int cspace = c->uiBColorType->value() + 1;

            switch (cspace)
            {
            case color::kHSV:
                hsv = color::rgb::to_hsv(rgba);
                break;
            case color::kHSL:
                hsv = color::rgb::to_hsl(rgba);
                break;
#ifdef TLRENDER_EXR
            case color::kCIE_XYZ:
                hsv = color::rgb::to_xyz(rgba);
                break;
            case color::kCIE_xyY:
                hsv = color::rgb::to_xyY(rgba);
                break;
            case color::kCIE_Lab:
                hsv = color::rgb::to_lab(rgba);
                break;
            case color::kCIE_Luv:
                hsv = color::rgb::to_luv(rgba);
                break;
#endif
            case color::kYUV:
                hsv = color::rgb::to_yuv(rgba);
                break;
            case color::kYDbDr:
                hsv = color::rgb::to_YDbDr(rgba);
                break;
            case color::kYIQ:
                hsv = color::rgb::to_yiq(rgba);
                break;
            case color::kITU_601:
                hsv = color::rgb::to_ITU601(rgba);
                break;
            case color::kITU_709:
                hsv = color::rgb::to_ITU709(rgba);
                break;
            case color::kRGB:
            default:
                hsv = rgba;
                break;
            }

            c->uiPixelH->value(float_printf(buf, hsv.r));
            c->uiPixelS->value(float_printf(buf, hsv.g));
            c->uiPixelV->value(float_printf(buf, hsv.b));

            mrv::BrightnessType brightness_type =
                (mrv::BrightnessType)c->uiLType->value();
            hsv.a = calculate_brightness(in, brightness_type);

            c->uiPixelL->value(float_printf(buf, hsv.a));

#ifndef __EMSCRIPTEN__
            c->redraw();
#endif
        }

        void TimelineViewport::updatePixelBar() noexcept
        {
            TLRENDER_P();
            const Fl_Widget* belowmouse = Fl::belowmouse();
            if (!p.ui->uiPixelBar->visible() || !visible_r() || belowmouse != this)
                return;

            const math::Size2i& r = getRenderSize();

            p.mousePos = _getFocus();

            constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
            image::Color4f rgba(NaN, NaN, NaN, NaN);
            bool inside = true;
            const auto& pos = _getRaster();
            if (p.environmentMapOptions.type == EnvironmentMapOptions::kNone &&
                (pos.x < 0 || pos.x >= r.w || pos.y < 0 || pos.y >= r.h))
                inside = false;

            if (inside)
            {
                _readPixel(rgba);
            }

            if (p.gotReadPixel)
                _updatePixelBar(rgba);
        }

        EnvironmentMapOptions
        TimelineViewport::getEnvironmentMapOptions() const noexcept
        {
            return _p->environmentMapOptions;
        }

        void TimelineViewport::setEnvironmentMapOptions(
            const EnvironmentMapOptions& value) noexcept
        {
            TLRENDER_P();
            if (p.environmentMapOptions == value)
                return;
            bool refresh = p.environmentMapOptions.type != value.type;
            p.environmentMapOptions = value;

#ifdef MRV2_NETWORK
            bool send = p.ui->uiPrefs->SendPanAndZoom->value();
            if (send)
            {
                Message opts = value;
                Message msg;
                msg["command"] = "setEnvironmentMapOptions";
                msg["value"] = opts;
                tcp->pushMessage(msg);
            }
#endif

            if (panel::environmentMapPanel)
            {
                panel::environmentMapPanel->setEnvironmentMapOptions(
                    p.environmentMapOptions);
            }

            if (refresh)
                refreshWindows();
            else
                redrawWindows();
        }

        void TimelineViewport::refreshWindows()
        {
#ifndef __EMSCRIPTEN__
            _p->ui->uiView->valid(0);
            _p->ui->uiView->redraw();
            if (_hasSecondaryViewport())
            {
                MyViewport* view = _p->ui->uiSecondary->viewport();
                view->valid(0);
                view->redraw();
            }
#endif
        }

        void TimelineViewport::updateOCIOOptions() noexcept
        {
            TLRENDER_P();

#ifdef TLRENDER_OCIO
            int screen = this->screen_num();
            timeline::OCIOOptions o = getOCIOOptions(screen);
            o.fileName = p.ui->uiPrefs->OCIOConfig->value();

            std::string input = ocio::ics(); //p.ui->uiICS->label();
            if (p.ui->uiICS->value() <= 0)
                input = "";
            o.input = input;

            PopupMenu* m = p.ui->uiOCIOView;
            int viewIndex = m->value();
            if (viewIndex >= 0)
            {
                const std::string& combined = ocio::view();
                ocio::splitView(combined, o.display, o.view);
            }

            std::string look = ocio::look();
            if (p.ui->uiOCIOLook->value() <= 0)
                look = "";
            o.look = look;

            if (!o.fileName.empty() &&
                (!o.input.empty() || (!o.display.empty() && !o.view.empty())))
                o.enabled = true;

            setOCIOOptions(o);

            int num_screens = Fl::screen_count();
            if (num_screens > 1)
            {
                setOCIOOptions(screen, o);
            }

            redrawWindows();
            panel::redrawThumbnails();
#endif
        }

        inline float calculate_fstop(float exposure) noexcept
        {
            float base = 3.0f; // for exposure 0 = f/8

            float seq1, seq2;

            float e = exposure * 0.5f;
            float v = (float)base + (float)int(-e);

            float f = fmod(fabs(exposure), 2.0f);
            if (exposure >= 0)
            {
                seq1 = 1.0f * powf(2.0f, v);     // 8
                seq2 = 1.4f * powf(2.0f, v - 1); // 5.6
            }
            else
            {
                seq1 = 1.0f * powf(2.0f, v); // 8
                seq2 = 1.4f * powf(2.0f, v); // 11
            }

            float fstop = seq1 * (1 - f) + f * seq2;
            return fstop;
        }

        void
        TimelineViewport::_pushColorMessage(const std::string& command, float value)
        {
#ifdef MRV2_NETWORK
            bool send = _p->ui->uiPrefs->SendColor->value();
            if (send)
            {
                tcp->pushMessage(command, value);
            }
#endif
        }

        void TimelineViewport::updateDisplayOptions() noexcept
        {
            TLRENDER_P();

            if (p.videoData.empty())
            {
                p.displayOptions.resize(1); // needed for image filters

                // \@note:
                // We don't reset gain/gamma/saturation here as there's
                // a small time when video data is empty and there's a
                // switch to a new clip.
                return;
            }

            timeline::DisplayOptions d = App::app->displayOptions();

            // Get these from the toggle menus

            // We toggle R,G,B,A channels from hotkeys

            float gamma = p.ui->uiGamma->value();
            _pushColorMessage("gamma", gamma);
            if (gamma != d.levels.gamma)
            {
                d.levels.gamma = gamma;
                d.levels.enabled = true;
                redraw();
            }

            d.exrDisplay.enabled = false;

            float gain = p.ui->uiGain->value();
            _pushColorMessage("gain", gain);
            d.color.brightness.x = gain;
            d.color.brightness.y = gain;
            d.color.brightness.z = gain;

            float saturation = p.ui->uiSaturation->value();
            p.ui->uiSaturationInput->value(saturation);
            _pushColorMessage("saturation", saturation);
            d.color.saturation.x = saturation;
            d.color.saturation.y = saturation;
            d.color.saturation.z = saturation;

            // Turn on color corrections if gain or saturation are not 1.
            if (!mrv::is_equal(gain, 1.F) || !mrv::is_equal(saturation, 1.F))
            {
                d.color.enabled = true;
            }

            // Calculate F-stop and make it red if gain not 1.
            if (!mrv::is_equal(gain, 1.F))
            {
                float exposure = (logf(gain) / logf(2.0f));
                float fstop = calculate_fstop(exposure);
                char buf[8];
                snprintf(buf, 8, "f/%1.1f", fstop);
                p.ui->uiFStop->copy_label(buf);
                p.ui->uiFStop->labelcolor(0xFF800000);
            }
            else
            {
                p.ui->uiFStop->copy_label("f/8");
                p.ui->uiFStop->labelcolor(p.ui->uiGain->labelcolor());
            }

            // If color panel is open, update it too.
            if (panel::colorPanel)
            {
                panel::colorPanel->setDisplayOptions(d);
            }
            _updateDisplayOptions(d);
        }

        void TimelineViewport::updateVideoLayers(int idx) noexcept
        {
            TLRENDER_P();

            const auto& player = getTimelinePlayer();
            if (!player)
                return;

            const auto& info = player->player()->getIOInfo();
            const auto& videos = info.video;

            int layerId = idx;
            if (layerId < 0)
            {
                // No explicit layer: use the one stored for the current A clip.
                layerId = 0;
                if (const auto item = App::app->filesModel()->observeA()->get())
                    layerId = static_cast<int>(item->videoLayer);
            }

            p.ui->uiColorChannel->clear();

            for (const auto& video : videos)
            {
                const std::string name = mrv::color::layer(video.name);
                p.ui->uiColorChannel->add(name.c_str());
            }

            p.ui->uiColorChannel->menu_end();

            if (p.ui->uiColorChannel->children() == 0)
            {
                p.ui->uiColorChannel->copy_label(_("(no image)"));
            }
            else
            {
                layerId = std::clamp(
                    layerId, 0, static_cast<int>(videos.size()) - 1);
                p.ui->uiColorChannel->value(layerId);
                _updateLayers();
            }
        }

        // This function is needed to force the repositioning of the
        // window/view before querying, for example, the mouse coordinates.
        void TimelineViewport::_refresh() noexcept
        {
            redraw();
            Fl::flush(); // force the redraw
        }

        bool TimelineViewport::_hasSecondaryViewport() const noexcept
        {
            TLRENDER_P();
            bool secondary = false;
            if (p.ui->uiSecondary && p.ui->uiSecondary->window()->visible())
                secondary = true;
            return secondary;
        }

        // Change the main window to fullscreen without modifying the
        // internal variables p.fullScreen nor p.presentation.
        void TimelineViewport::_setFullScreen(bool active) noexcept
        {
            TLRENDER_P();
            MainWindow* w;
            MyViewport* view;

            bool secondary = _hasSecondaryViewport();
            if (secondary)
            {
                w = p.ui->uiSecondary->window();
                view = p.ui->uiSecondary->viewport();
            }
            else
            {
                w = p.ui->uiMain;
                view = p.ui->uiView;
            }

            if (!active)
            {
                if (w->fullscreen_active())
                {
                    w->fullscreen_off();
                    w->wait_for_expose();
                }
            }
            else
            {
                if (!w->fullscreen_active())
                {
                    w->fullscreen();
                    w->wait_for_expose();

                    if (!secondary)
                    {
                        // When fullscreen happens, the tool group bar also resizes
                        // on width, so we need to bring it back to its originazl
                        // size.
                        p.ui->uiRegion->layout();

                        p.ui->uiViewGroup->layout();
                        p.ui->uiViewGroup->redraw();
                    }
                }
            }
            
            w->fill_menu(p.ui->uiMenuBar);
        }

        bool TimelineViewport::getPresentationMode() const noexcept
        {
            return _p->presentation;
        }

        //! Set or unset the window to full screen and hide/show all bars.
        void TimelineViewport::setPresentationMode(bool active) noexcept
        {
            TLRENDER_P();

            if (p.presentation == active)
                return;

            const bool secondary = _hasSecondaryViewport();
            auto* target = secondary ? p.ui->uiSecondary->viewport()
                           : reinterpret_cast<MyViewport*>(this);

            if (!active)
            {
                int vsync = p.ui->uiPrefs->OpenGLVsync->value();
                if (vsync == MonitorVSync::kVSyncPresentationOnly ||
                    vsync == MonitorVSync::kVSyncNone)
                {
                    target->swap_interval(0);
                    p.ui->uiTimeline->swap_interval(0);
                }
                else if (vsync == MonitorVSync::kVSyncAlways)
                {
                    target->swap_interval(1);
                    if (!secondary)
                        p.ui->uiTimeline->swap_interval(1);
                }
                if (!p.fullScreen)
                    _setFullScreen(false);
                if (p.ui->uiView == reinterpret_cast<MyViewport*>(this))
                    Fl::add_timeout(
                        kFullScreenTimeout,
                        (Fl_Timeout_Handler)restore_ui_state, p.ui);
                _updateCursor();
            }
            else
            {
                target->top_window()->clear_border();
                int vsync = p.ui->uiPrefs->OpenGLVsync->value();
                if (vsync == MonitorVSync::kVSyncPresentationOnly ||
                    vsync == MonitorVSync::kVSyncAlways)
                {
                    target->swap_interval(1);
                    if (!secondary)
                        p.ui->uiTimeline->swap_interval(1);
                }
                else if (vsync == MonitorVSync::kVSyncNone)
                {
                    target->swap_interval(0);
                    p.ui->uiTimeline->swap_interval(0);
                }
                save_ui_state(p.ui);
                if (!_hasSecondaryViewport())
                {
                    hide_ui_state(p.ui);
                }
                _setFullScreen(active);
                p.presentationTime = std::chrono::high_resolution_clock::now();
                target->take_focus();
            }
            p.presentation = active;
        }

        bool TimelineViewport::getFullScreenMode() const noexcept
        {
            return _p->fullScreen;
        }

        //! Set or unset the window to full screen but don't hide any bars
        void TimelineViewport::setFullScreenMode(bool active) noexcept
        {
            TLRENDER_P();

            if (p.fullScreen == active)
                return;

            p.fullScreen = active;

            if (!active)
            {
                int vsync = p.ui->uiPrefs->OpenGLVsync->value();
                if (vsync == MonitorVSync::kVSyncPresentationOnly ||
                    vsync == MonitorVSync::kVSyncNone)
                {
                    swap_interval(0);
                    p.ui->uiTimeline->swap_interval(0);
                }
                else if (vsync == MonitorVSync::kVSyncAlways)
                {
                    swap_interval(1);
                    p.ui->uiTimeline->swap_interval(1);
                }
                if (!p.presentation)
                    _setFullScreen(false);
                Fl::add_timeout(
                    kFullScreenTimeout,
                    (Fl_Timeout_Handler)restore_ui_state, p.ui);
                p.presentation = false;
            }
            else
            {
                int vsync = p.ui->uiPrefs->OpenGLVsync->value();
                if (vsync == MonitorVSync::kVSyncPresentationOnly ||
                    vsync == MonitorVSync::kVSyncAlways)
                {
                    swap_interval(1);
                    p.ui->uiTimeline->swap_interval(1);
                }
                else
                {
                    swap_interval(0);
                    p.ui->uiTimeline->swap_interval(0);
                }
                if (p.presentation)
                    restore_ui_state(p.ui);
                save_ui_state(p.ui);
                _setFullScreen(true);
                p.presentation = false;
            }
        }

        void TimelineViewport::setMaximized() noexcept
        {
            TLRENDER_P();
            MainWindow* w = p.ui->uiMain;
            w->maximize();
        }

        void TimelineViewport::_updateLayers()
        {
            TLRENDER_P();

            const TimelinePlayer* player = getTimelinePlayer();
            if (!player)
                return;

            const auto& info = player->player()->getIOInfo();

            const auto& videos = info.video;
            if (videos.empty())
                return;

            int layerId = p.ui->uiColorChannel->value();
            layerId = std::clamp(layerId, 0,
                                 static_cast<int>(videos.size()-1));

            std::string name = mrv::color::layer(videos[layerId].name);

            auto d = App::app->displayOptions();
            switch (d.channels)
            {
            case timeline::Channels::Red:
                name += " (R)";
                break;
            case timeline::Channels::Green:
                name += " (G)";
                break;
            case timeline::Channels::Blue:
                name += " (B)";
                break;
            case timeline::Channels::Alpha:
                name += " (A)";
                break;
            case timeline::Channels::Lumma:
                name += " (L)";
                break;
            case timeline::Channels::Color:
            default:
                break;
            }

            p.ui->uiColorChannel->copy_label(name.c_str());
            p.ui->uiColorChannel->redraw();
        }

        void TimelineViewport::_updateDisplayOptions(
            const timeline::DisplayOptions& d) noexcept
        {
            TLRENDER_P();

            p.displayOptions.resize(p.videoData.size());
            for (auto& display : p.displayOptions)
            {
                display = d;
            }

            _updateLayers();

#ifdef MRV2_NETWORK
            const auto outputDevice = App::app->outputDevice();
            if (outputDevice)
                outputDevice->setDisplayOptions({d});
#endif

            redraw();
        }

        void TimelineViewport::_updateMonitorDisplayView(
            const int screen, const timeline::OCIOOptions& o) const noexcept
        {
            TLRENDER_P();

            if (reinterpret_cast<const MyViewport*>(this) != p.ui->uiView)
                return;

            if (screen != p.previous_screen)
            {
                p.previous_screen = screen;
                const std::string& combined = ocio::combineView(o.display, o.view);
                p.ui->uiOCIOView->copy_label(combined.c_str());
            }
        }

        void TimelineViewport::hsv_to_info(
            const image::Color4f& hsv, area::Info& info) const noexcept
        {
            info.hsv.mean.r += hsv.r;
            info.hsv.mean.g += hsv.g;
            info.hsv.mean.b += hsv.b;
            info.hsv.mean.a += hsv.a;

            if (hsv.r < info.hsv.min.r)
                info.hsv.min.r = hsv.r;
            if (hsv.g < info.hsv.min.g)
                info.hsv.min.g = hsv.g;
            if (hsv.b < info.hsv.min.b)
                info.hsv.min.b = hsv.b;
            if (hsv.a < info.hsv.min.a)
                info.hsv.min.a = hsv.a;

            if (hsv.r > info.hsv.max.r)
                info.hsv.max.r = hsv.r;
            if (hsv.g > info.hsv.max.g)
                info.hsv.max.g = hsv.g;
            if (hsv.b > info.hsv.max.b)
                info.hsv.max.b = hsv.b;
            if (hsv.a > info.hsv.max.a)
                info.hsv.max.a = hsv.a;
        }

        image::Color4f TimelineViewport::rgba_to_hsv(
            int hsv_colorspace, image::Color4f& rgba) const noexcept
        {
            image::Color4f hsv;

            switch (hsv_colorspace)
            {
            case color::kHSV:
                hsv = color::rgb::to_hsv(rgba);
                break;
            case color::kHSL:
                hsv = color::rgb::to_hsl(rgba);
                break;
#ifdef TLRENDER_HSV
            case color::kCIE_XYZ:
                hsv = color::rgb::to_xyz(rgba);
                break;
            case color::kCIE_xyY:
                hsv = color::rgb::to_xyY(rgba);
                break;
            case color::kCIE_Lab:
                hsv = color::rgb::to_lab(rgba);
                break;
            case color::kCIE_Luv:
                hsv = color::rgb::to_luv(rgba);
                break;
#endif
            case color::kYUV:
                hsv = color::rgb::to_yuv(rgba);
                break;
            case color::kYDbDr:
                hsv = color::rgb::to_YDbDr(rgba);
                break;
            case color::kYIQ:
                hsv = color::rgb::to_yiq(rgba);
                break;
            case color::kITU_601:
                hsv = color::rgb::to_ITU601(rgba);
                break;
            case color::kITU_709:
                hsv = color::rgb::to_ITU709(rgba);
                break;
            case color::kRGB:
            default:
                hsv = rgba;
                break;
            }
            return hsv;
        }

        void TimelineViewport::_getPixelValue(
            image::Color4f& rgba, const std::shared_ptr<image::Image>& image,
            const math::Vector2i& pos) const noexcept
        {
            TLRENDER_P();
            image::PixelType type = image->getPixelType();
            uint8_t channels = image::getChannelCount(type);
            uint8_t depth = image::getBitDepth(type) / 8;
            const auto& info = image->getInfo();
            auto pixelAspectRatio = info.size.pixelAspectRatio;
            image::VideoLevels videoLevels = info.videoLevels;
            const math::Vector4f& yuvCoefficients =
                getYUVCoefficients(info.yuvCoefficients);
            auto size = image->getSize();

            const uint8_t* data = image->getData();
            int X = pos.x / pixelAspectRatio;
#ifdef VULKAN_BACKEND
            int Y = pos.y;
#endif
#if defined(OPENGL_BACKEND) || defined(WEBGPU_BACKEND)
            int Y = size.h - pos.y - 1;
#endif
            if (p.displayOptions[0].mirror.x)
                X = size.w - X - 1;
            if (p.displayOptions[0].mirror.y)
                Y = size.h - Y - 1;

            // Do some sanity check just in case
            if (X < 0 || Y < 0 || X >= size.w || Y >= size.h)
                return;

            size_t stride;
            size_t offset = (Y * size.w + X);

            switch (type)
            {
            case image::PixelType::YUV_420P_U8:
            case image::PixelType::YUV_422P_U8:
            case image::PixelType::YUV_444P_U8:
            case image::PixelType::YUV_420SP_U8:
            case image::PixelType::YUV_422SP_U8:
            case image::PixelType::YUV_444SP_U8:
                break;
            case image::PixelType::YUV_420P_U16:
            case image::PixelType::YUV_422P_U16:
            case image::PixelType::YUV_444P_U16:
            case image::PixelType::YUV_420SP_U16:
            case image::PixelType::YUV_422SP_U16:
            case image::PixelType::YUV_444SP_U16:
                break;
            case image::PixelType::RGB_U10:
                offset *= sizeof(uint32_t);
                break;
            default:
                offset *= channels * depth;
                break;
            }


            rgba.a = 1.0f;
            switch (type)
            {
            case image::PixelType::L_U8:
                if (!data) return;
                rgba.r = data[offset] / 255.0f;
                rgba.g = data[offset] / 255.0f;
                rgba.b = data[offset] / 255.0f;
                break;
            case image::PixelType::LA_U8:
                if (!data) return;
                rgba.r = data[offset] / 255.0f;
                rgba.g = data[offset] / 255.0f;
                rgba.b = data[offset] / 255.0f;
                rgba.a = data[offset + 1] / 255.0f;
                break;
            case image::PixelType::L_U16:
            {
                if (!data) return;
                uint16_t* f = (uint16_t*)(&data[offset]);
                rgba.r = f[0] / 65535.0f;
                rgba.g = f[0] / 65535.0f;
                rgba.b = f[0] / 65535.0f;
                break;
            }
            case image::PixelType::LA_U16:
            {
                if (!data) return;
                uint16_t* f = (uint16_t*)(&data[offset]);
                rgba.r = f[0] / 65535.0f;
                rgba.g = f[0] / 65535.0f;
                rgba.b = f[0] / 65535.0f;
                rgba.a = f[1] / 65535.0f;
                break;
            }
            case image::PixelType::L_U32:
            {
                if (!data) return;
                uint32_t* f = (uint32_t*)(&data[offset]);
                constexpr float max =
                    static_cast<float>(std::numeric_limits<uint32_t>::max());
                rgba.r = f[0] / max;
                rgba.g = f[0] / max;
                rgba.b = f[0] / max;
                break;
            }
            case image::PixelType::LA_U32:
            {
                if (!data) return;
                uint32_t* f = (uint32_t*)(&data[offset]);
                constexpr float max =
                    static_cast<float>(std::numeric_limits<uint32_t>::max());
                rgba.r = f[0] / max;
                rgba.g = f[0] / max;
                rgba.b = f[0] / max;
                rgba.a = f[1] / max;
                break;
            }
            case image::PixelType::L_F16:
            {
                if (!data) return;
                half* f = (half*)(&data[offset]);
                rgba.r = f[0];
                rgba.g = f[0];
                rgba.b = f[0];
                break;
            }
            case image::PixelType::LA_F16:
            {
                if (!data) return;
                half* f = (half*)(&data[offset]);
                rgba.r = f[0];
                rgba.g = f[0];
                rgba.b = f[0];
                rgba.a = f[1];
                break;
            }
            case image::PixelType::RGB_U8:
                if (!data) return;
                rgba.r = data[offset] / 255.0f;
                rgba.g = data[offset + 1] / 255.0f;
                rgba.b = data[offset + 2] / 255.0f;
                break;
            case image::PixelType::RGB_U10:
            {
                if (!data) return;
                constexpr float max = 1023.F;

                uint32_t packed = *((uint32_t*)&data[offset]);
                if (tl::memory::getEndian() != info.layout.endian)
                    packed = byteSwap32(packed);

                image::U10 f = *((image::U10*)&packed);
                rgba.r = f.r / max;
                rgba.g = f.g / max;
                rgba.b = f.b / max;
                break;
            }
            case image::PixelType::RGBA_U8:
                if (!data) return;
                rgba.r = data[offset] / 255.0f;
                rgba.g = data[offset + 1] / 255.0f;
                rgba.b = data[offset + 2] / 255.0f;
                rgba.a = data[offset + 3] / 255.0f;
                break;
            case image::PixelType::RGB_U16:
            {
                if (!data) return;
                uint16_t* f = (uint16_t*)(&data[offset]);
                rgba.r = f[0] / 65535.0f;
                rgba.g = f[1] / 65535.0f;
                rgba.b = f[2] / 65535.0f;
                break;
            }
            case image::PixelType::RGBA_U16:
            {
                if (!data) return;
                uint16_t* f = (uint16_t*)(&data[offset]);
                rgba.r = f[0] / 65535.0f;
                rgba.g = f[1] / 65535.0f;
                rgba.b = f[2] / 65535.0f;
                rgba.a = f[3] / 65535.0f;
                break;
            }
            case image::PixelType::RGB_U32:
            {
                if (!data) return;
                uint32_t* f = (uint32_t*)(&data[offset]);
                constexpr float max =
                    static_cast<float>(std::numeric_limits<uint32_t>::max());
                rgba.r = f[0] / max;
                rgba.g = f[1] / max;
                rgba.b = f[2] / max;
                break;
            }
            case image::PixelType::RGBA_U32:
            {
                if (!data) return;
                uint32_t* f = (uint32_t*)(&data[offset]);
                constexpr float max =
                    static_cast<float>(std::numeric_limits<uint32_t>::max());
                rgba.r = f[0] / max;
                rgba.g = f[1] / max;
                rgba.b = f[2] / max;
                rgba.a = f[3] / max;
                break;
            }
            case image::PixelType::RGB_F16:
            {
                if (!data) return;
                half* f = (half*)(&data[offset]);
                rgba.r = f[0];
                rgba.g = f[1];
                rgba.b = f[2];
                break;
            }
            case image::PixelType::RGBA_F16:
            {
                half* f = (half*)(&data[offset]);
                rgba.r = f[0];
                rgba.g = f[1];
                rgba.b = f[2];
                rgba.a = f[3];
                break;
            }
            case image::PixelType::RGB_F32:
            {
                if (!data) return;
                float* f = (float*)(&data[offset]);
                rgba.r = f[0];
                rgba.g = f[1];
                rgba.b = f[2];
                break;
            }
            case image::PixelType::RGBA_F32:
            {
                if (!data) return;
                float* f = (float*)(&data[offset]);
                rgba.r = f[0];
                rgba.g = f[1];
                rgba.b = f[2];
                rgba.a = f[3];
                break;
            }
            case image::PixelType::YUV_420P_U8:
            {
                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0);
                offset = Y * stride + X;
                rgba.r = data[offset] / 255.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1);
                offset = (Y / 2) * stride + X / 2;
                rgba.g = data[offset] / 255.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2);
                offset = (Y / 2) * stride + X / 2;
                rgba.b = data[offset] / 255.0f;


                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_422P_U8:
            {
                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0);
                offset = Y * stride + X;
                rgba.r = data[offset] / 255.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1);
                offset = Y * stride + X / 2;
                rgba.g = data[offset] / 255.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2);
                offset = Y * stride + X / 2;
                rgba.b = data[offset] / 255.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_444P_U8:
            {
                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0);
                offset = Y * stride + X;
                rgba.r = data[offset] / 255.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1);
                offset = Y * stride + X;
                rgba.g = data[offset] / 255.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2);
                offset = Y * stride + X;
                rgba.b = data[offset] / 255.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_420P_U10:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 1023.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = (Y / 2) * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 1023.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = (Y / 2) * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 1023.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_420P_U12:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 4095.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = (Y / 2) * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 4095.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = (Y / 2) * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 4095.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_420P_U16:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 65535.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = (Y / 2) * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 65535.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = (Y / 2) * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 65535.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_422P_U10:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 1023.F;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = Y * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 1023.F;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = Y * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 1023.F;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_422P_U12:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 4095.F;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = Y * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 4095.F;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = Y * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 4095.F;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_422P_U16:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 65535.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = Y * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 65535.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = Y * stride + X / 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 65535.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_444P_U10:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 1023.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 1023.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 1023.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_444P_U12:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 4095.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 4095.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 4095.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_444P_U16:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 65535.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 65535.0f;

                data = image->getPlaneData(2);
                stride = image->getLineSize(2) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.b = f[offset] / 65535.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_420SP_U8:
            {
                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0);
                offset = Y * stride + X;
                rgba.r = data[offset] / 255.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1);
                offset = (Y / 2) * stride + (X / 2) * 2;
                rgba.g = data[offset] / 255.0f;
                rgba.b = data[offset + 1] / 255.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_422SP_U8:
            {
                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0);
                offset = Y * stride + X;
                rgba.r = data[offset] / 255.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1);
                offset = Y * stride + (X / 2) * 2;
                rgba.g = data[offset] / 255.0f;
                rgba.b = data[offset + 1] / 255.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_444SP_U8:
            {
                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0);
                offset = Y * stride + X;
                rgba.r = data[offset] / 255.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1);
                offset = Y * stride + X * 2;
                rgba.g = data[offset] / 255.0f;
                rgba.b = data[offset + 1] / 255.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_420SP_U16:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 65535.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = (Y / 2) * stride + (X / 2) * 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 65535.0f;
                rgba.b = f[offset + 1] / 65535.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_422SP_U16:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 65535.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = Y * stride + (X / 2) * 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 65535.0f;
                rgba.b = f[offset + 1] / 65535.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            case image::PixelType::YUV_444SP_U16:
            {
                const uint16_t* f;

                data = image->getPlaneData(0);
                if (!data) return;
                stride = image->getLineSize(0) / sizeof(uint16_t);
                offset = Y * stride + X;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.r = f[offset] / 65535.0f;

                data = image->getPlaneData(1);
                stride = image->getLineSize(1) / sizeof(uint16_t);
                offset = Y * stride + X * 2;
                f = reinterpret_cast<const uint16_t*>(data);
                rgba.g = f[offset] / 65535.0f;
                rgba.b = f[offset + 1] / 65535.0f;

                color::checkLevels(rgba, videoLevels);
                rgba = color::YPbPr::to_rgb(rgba, yuvCoefficients);
                break;
            }
            default:
                break;
            }
        }

        void TimelineViewport::_calculateColorAreaRawValues(
            area::Info& info) const noexcept
        {
            TLRENDER_P();

#ifdef __EMSCRIPTEN__
            auto c = p.ui;
#else
            PixelToolBarClass* c = p.ui->uiPixelWindow;
#endif
            BrightnessType brightness_type = (BrightnessType)c->uiLType->value();
            int hsv_colorspace = c->uiBColorType->value() + 1;

            int maxX = info.box.max.x;
            int maxY = info.box.max.y;

            for (int Y = info.box.y(); Y <= maxY; ++Y)
            {
                for (int X = info.box.x(); X <= maxX; ++X)
                {
                    image::Color4f rgba, hsv;
                    rgba.r = rgba.g = rgba.b = rgba.a = 0.f;

                    math::Vector2i pos(X, Y);
                    for (const auto& video : p.videoData)
                    {
                        for (const auto& layer : video.layers)
                        {
                            const auto image = layer.image;

                            image::Color4f pixel, pixelB;

                            if (image && image->isValid())
                                _getPixelValue(pixel, image, pos);

                            const auto imageB = layer.image;
                            if (imageB && imageB->isValid())
                            {
                                _getPixelValue(pixelB, imageB, pos);

                                if (layer.transition ==
                                    timeline::Transition::Dissolve)
                                {
                                    float f2 = layer.transitionValue;
                                    float f = 1.0 - f2;
                                    pixel.r = pixel.r * f + pixelB.r * f2;
                                    pixel.g = pixel.g * f + pixelB.g * f2;
                                    pixel.b = pixel.b * f + pixelB.b * f2;
                                    pixel.a = pixel.a * f + pixelB.a * f2;
                                }
                            }
                            rgba.r += pixel.r;
                            rgba.g += pixel.g;
                            rgba.b += pixel.b;
                            rgba.a += pixel.a;
                        }

                        info.rgba.mean.r += rgba.r;
                        info.rgba.mean.g += rgba.g;
                        info.rgba.mean.b += rgba.b;
                        info.rgba.mean.a += rgba.a;

                        if (rgba.r < info.rgba.min.r)
                            info.rgba.min.r = rgba.r;
                        if (rgba.g < info.rgba.min.g)
                            info.rgba.min.g = rgba.g;
                        if (rgba.b < info.rgba.min.b)
                            info.rgba.min.b = rgba.b;
                        if (rgba.a < info.rgba.min.a)
                            info.rgba.min.a = rgba.a;

                        if (rgba.r > info.rgba.max.r)
                            info.rgba.max.r = rgba.r;
                        if (rgba.g > info.rgba.max.g)
                            info.rgba.max.g = rgba.g;
                        if (rgba.b > info.rgba.max.b)
                            info.rgba.max.b = rgba.b;
                        if (rgba.a > info.rgba.max.a)
                            info.rgba.max.a = rgba.a;

                        hsv = rgba_to_hsv(hsv_colorspace, rgba);
                        hsv.a = calculate_brightness(rgba, brightness_type);
                        hsv_to_info(hsv, info);
                    }
                }
            }

            int num = info.box.w() * info.box.h();
            info.rgba.mean.r /= num;
            info.rgba.mean.g /= num;
            info.rgba.mean.b /= num;
            info.rgba.mean.a /= num;

            info.rgba.diff.r = info.rgba.max.r - info.rgba.min.r;
            info.rgba.diff.g = info.rgba.max.g - info.rgba.min.g;
            info.rgba.diff.b = info.rgba.max.b - info.rgba.min.b;
            info.rgba.diff.a = info.rgba.max.a - info.rgba.min.a;

            info.hsv.mean.r /= num;
            info.hsv.mean.g /= num;
            info.hsv.mean.b /= num;
            info.hsv.mean.a /= num;

            info.hsv.diff.r = info.hsv.max.r - info.hsv.min.r;
            info.hsv.diff.g = info.hsv.max.g - info.hsv.min.g;
            info.hsv.diff.b = info.hsv.max.b - info.hsv.min.b;
            info.hsv.diff.a = info.hsv.max.a - info.hsv.min.a;
        }

        void TimelineViewport::_mallocBuffer() const noexcept
        {
            TLRENDER_P();

            const math::Box2i box = p.colorAreaInfo.box;

            const uint32_t W = box.w();
            const uint32_t H = box.h();

            unsigned dataSize = W * H * 4 * sizeof(float);

            if (dataSize != p.rawImageSize || !p.image)
            {
                if (p.rawImage)
                    free(p.image);
                p.image = (float*)malloc(dataSize);
                p.rawImageSize = dataSize;
                p.rawImage = true;
            }
        }

        void TimelineViewport::_mapBuffer() const noexcept
        {
            TLRENDER_P();

            _mallocBuffer();
            if (!p.image)
                return;

            const math::Box2i box = p.colorAreaInfo.box;

            const uint32_t x = box.x();
            const uint32_t y = box.y();
            const uint32_t w = box.w();
            const uint32_t h = box.h();

            for (int Y = 0; Y < h; ++Y)
            {
                for (int X = 0; X < w; ++X)
                {
                    float* data = reinterpret_cast<float*>(p.image);
                    image::Color4f& rgba = (image::Color4f&)data[(X + w * Y) * 4];
                    rgba.r = rgba.g = rgba.b = rgba.a = 0.f;

                    math::Vector2i pos(X + x, Y + y);
                    for (const auto& video : p.videoData)
                    {
                        for (const auto& layer : video.layers)
                        {
                            image::Color4f pixel, pixelB;

                            const auto image = layer.image;
                            if (image && image->isValid())
                                _getPixelValue(pixel, image, pos);

                            const auto imageB = layer.imageB;
                            if (imageB && imageB->isValid())
                            {
                                _getPixelValue(pixelB, imageB, pos);

                                if (layer.transition ==
                                    timeline::Transition::Dissolve)
                                {
                                    float f2 = layer.transitionValue;
                                    float f = 1.0 - f2;
                                    pixel.r = pixel.r * f + pixelB.r * f2;
                                    pixel.g = pixel.g * f + pixelB.g * f2;
                                    pixel.b = pixel.b * f + pixelB.b * f2;
                                    pixel.a = pixel.a * f + pixelB.a * f2;
                                }
                            }
                            rgba.r += pixel.r;
                            rgba.g += pixel.g;
                            rgba.b += pixel.b;
                            rgba.a += pixel.a;
                        }
#ifdef OPENGL_BACKEND
                        std::swap(rgba.r, rgba.b);
#endif
                    }
                }
            }
        }

        void TimelineViewport::_unmapBuffer() const noexcept
        {
            TLRENDER_P();
            if (p.rawImage)
            {
                free(p.image);
                p.image = nullptr;
                p.rawImage = true;
            }
        }

        const image::Color4f* TimelineViewport::image() const
        {
            return (image::Color4f*)(_p->image);
        }

        void TimelineViewport::_addAnnotationShapePoint() const
        {
#ifdef MRV2_NETWORK
            // We should not update tcp client when not needed
            if (dynamic_cast< DummyClient* >(tcp))
                return;

            const auto player = getTimelinePlayer();
            if (!player)
                return;

            auto annotation = player->getAnnotation();
            if (!annotation)
                return;
            auto shape = annotation->lastShape().get();
            if (!shape)
                return;

            auto path = dynamic_cast< draw::PathShape* >(shape);
            if (path == nullptr)
                return;

            draw::Point pnt = path->pts.back();

#if defined(OPENGL_BACKEND) || defined(WEBGPU_BACKEND)
            math::Size2i size = getRenderSize();
            pnt.y = size.h - pnt.y;
#endif

            nlohmann::json json = pnt;

            Message msg;
            msg["command"] = "Add Shape Point";
            msg["value"] = json;

            tcp->pushMessage(msg);
#endif
        }

        void TimelineViewport::_updateAnnotationShape() const
        {
            _pushAnnotationShape("Update Shape");
        }

        // This routine is used for text shapes only.
        void TimelineViewport::_endAnnotationShape() const
        {
            TLRENDER_P();
            updateUndoRedoButtons();
            _pushAnnotationShape("End Shape");
        }

        void TimelineViewport::_createAnnotationShape(const bool laser) const
        {
            TLRENDER_P();
            if (!laser)
                updateUndoRedoButtons();
            _pushAnnotationShape("Create Shape");
        }

        //! Set selection area.
        void TimelineViewport::setSelectionArea(const math::Box2i& area) noexcept
        {
            TLRENDER_P();
            if (p.selection == area)
                return;

            p.selection = area;

            // Check min < max
            if (p.selection.min.x > p.selection.max.x)
            {
                std::swap(p.selection.min.x, p.selection.max.x);
            }
            if (p.selection.min.y > p.selection.max.y)
            {
                std::swap(p.selection.min.y, p.selection.max.y);
            }

            redrawWindows();

#ifdef MRV2_NETWORK
            bool send = p.ui->uiPrefs->SendColor->value();
            if (send)
            {
                Message msg;
                Message selection = p.selection;
                msg["command"] = "Selection Area";
                msg["value"] = selection;
                tcp->pushMessage(msg);
            }
#endif
        }

        bool TimelineViewport::getShowAnnotations() const noexcept
        {
            TLRENDER_P();

            return p.showAnnotations;
        }

        void TimelineViewport::setShowAnnotations(const bool value) noexcept
        {
            TLRENDER_P();

            if (value == p.showAnnotations)
                return;
            p.showAnnotations = value;
            redrawWindows();

#ifdef MRV2_NETWORK
            bool send = p.ui->uiPrefs->SendAnnotations->value();
            if (send)
            {
                Message msg;
                msg["command"] = "Show Annotations";
                msg["value"] = value;
                tcp->pushMessage(msg);
            }
#endif
        }

        void TimelineViewport::setShowVideo(bool value) noexcept
        {
            TLRENDER_P();

            if (value == p.showVideo)
                return;

            p.showVideo = value;
            redrawWindows();
        }

        void TimelineViewport::showImage(const std::shared_ptr<image::Image>& image)
        {
            TLRENDER_P();
            if (!image->isValid())
                return;

            if (p.player)
            {
                p.player->stop();
            }

            p.videoData.clear();

            timeline::VideoFrame data;
            data.size = image->getSize();
            if (p.player)
            {
                data.time = p.player->currentTime();
            }
            else
            {
                data.time = OTIO_NS::RationalTime(0.F, 24.F);
                activate();
            }

            timeline::VideoLayer layer;
            layer.image = image;

            data.layers.push_back(layer);
            p.videoData.push_back(data);

            _frameView();

            redraw();

            Fl::flush();
        }

        void TimelineViewport::updateUndoRedoButtons() const noexcept
        {
            TLRENDER_P();

            bool hasUndo = false, hasRedo = false;
            auto player = getTimelinePlayer();
            if (player)
            {
                hasUndo |= player->hasUndo();
                hasRedo |= player->hasRedo();
            }

            if (hasUndo)
            {
                p.ui->uiUndoDraw->bind_image(MRV2_LOAD_SVG(Undo));
                p.ui->uiUndoDraw->activate();
            }
            else
            {
                p.ui->uiUndoDraw->bind_image(MRV2_LOAD_SVG(Undo_deactive));
                p.ui->uiUndoDraw->deactivate();
            }

            if (hasRedo)
            {
                p.ui->uiRedoDraw->bind_image(MRV2_LOAD_SVG(Redo));
                p.ui->uiRedoDraw->activate();
            }
            else
            {
                p.ui->uiRedoDraw->bind_image(MRV2_LOAD_SVG(Redo_deactive));
                p.ui->uiRedoDraw->deactivate();
            }
        }

        float TimelineViewport::_getPenSize() const noexcept
        {
            const float kPenSizeMultiplier = 800.F;
            const auto settings = App::app->settings();
            std_any value;
            float pen_size = static_cast<float>(settings->getValue<int>(kPenSize));
            auto renderSize = getRenderSize();
            pen_size *= renderSize.h / kPenSizeMultiplier;
            if (pen_size < 1.0F)
                pen_size = 1.0F;
            return pen_size;
        }

        float TimelineViewport::_getZoomSpeedValue() const noexcept
        {
            int idx = _p->ui->uiPrefs->ZoomSpeed->value();
            const float speedValues[] = {0.1F, 0.25F, 0.5F};
            return speedValues[idx];
        }

        tl::image::Tags
        TimelineViewport::getTags() const noexcept
        {
            return _p->tagData;
        }


        void TimelineViewport::setAutoICS()
        {
            TLRENDER_P();

            _getHDR();
        }

        void TimelineViewport::_getHDR() noexcept
        {
            TLRENDER_P();

            if (p.videoData.empty() || p.videoData[0].layers.empty() ||
                !p.videoData[0].layers[0].image)
            {
                p.ocio_disabled = false;
                return;
            }

            auto hdrData = p.videoData[0].layers[0].image->getHDR();
            if (hdrData)
            {
                // When we have video data, we must tonemap it with libplacebo.
                p.hdrOptions.tonemap = p.tonemap;
                p.hdrOptions.hdrData = *hdrData;

#ifdef TLRENDER_OCIO
                if (p.ui->uiPrefs->uiOCIONotOnVideos->value())
                    p.ocio_disabled = true;
                else
                    p.ocio_disabled = false;
#endif
            }
            else
            {
                auto path = p.player->player()->getPath();
                if (file::isOTIO(path))
                {
                    // We have an otio timeline.  Get the clip name from the
                    // tag and recreate the path for checking if it is a movie
                    // or sequence of OpenEXR's for example.
                    auto tags = p.videoData[0].layers[0].image->getTags();
                    if (tags.find("otioClipName") != tags.end())
                    {
                        path = file::Path(tags["otioClipName"]);
                    }
                }

                const auto extension = path.getExtension();
                if (file::isMovie(extension))
                {
                    p.hdrOptions.tonemap = p.tonemap;
                    p.hdrOptions.hdrData = image::nameToPrimaries("BT709");

#ifdef TLRENDER_OCIO
                    if (p.ui->uiPrefs->uiOCIONotOnVideos->value())
                        p.ocio_disabled = true;
                    else
                        p.ocio_disabled = false;
#endif
                }
                else if (file::isSRGB(extension))
                {
                    p.hdrOptions.tonemap = p.tonemap;
                    p.hdrOptions.hdrData = image::nameToPrimaries("SRGB");

#ifdef TLRENDER_OCIO
                    if (p.ui->uiPrefs->uiOCIONotOnVideos->value())
                        p.ocio_disabled = true;
                    else
                        p.ocio_disabled = false;
#endif
                }
                else
                {
                    // A linear or log image.  Do not tonemap with
                    // libplacebo.
                    p.hdrOptions.tonemap = false;

                    // Make sure ocio is enabled.
                    p.ocio_disabled = false;

                    const std::string help =
                        _("Automatically select Input Color Space\n"
                          "from file and OpenEXR metadata.  ");

#ifdef TLRENDER_OCIO
                    // Handle OCIO Auto ICS
                    if (p.ui->uiAutoICS->value())
                    {
                        bool autoUnmatched;
                        std::string autoName;
                        std::string autoSource;
                        std::string name = ocio::autoICS(autoUnmatched,
                                                         autoName,
                                                         autoSource);

                        if (!name.empty() && name != p.ocioOptions.input)
                        {
                            ocio::setIcs(name);
                            const std::string tooltip =
                                string::Format(_("{0}Currently: {1} from {2}"))
                                .arg(help)
                                .arg(autoName)
                                .arg(autoSource);
                            p.ui->uiAutoICS->copy_tooltip(tooltip.c_str());
                        }
                    }
                    else
                    {
                        p.ui->uiAutoICS->copy_tooltip(help.c_str());
                    }
#endif

                    // We pass BT709 metadata unless OCIO changes it in
                    // Viewport::_updateHDRMetadata().
                    p.hdrOptions.hdrData = image::nameToPrimaries("BT709");
                }
            }
        }

        void TimelineViewport::_getTags() noexcept
        {
            TLRENDER_P();

            p.tagData.clear();

            if (!p.player)
                return;

            char buf[1024];

            const auto& player = p.player->player();
            const auto& info = player->getIOInfo();
            for (const auto& tag : info.tags)
            {
                const std::string& key = tag.first;
                const std::string rendererKey = "Renderer ";
                if (key.compare(0, rendererKey.size(), rendererKey) == 0)
                    continue;
                p.tagData[key] = tag.second;
            }

            if (!p.videoData.empty() && !p.videoData[0].layers.empty() &&
                p.videoData[0].layers[0].image)
            {
                if (p.displayOptions.empty() ||
                    p.displayOptions[0].hdrInfo == timeline::HDRInformation::Inactive)
                {
                    p.hdrOptions.tonemap = true;
                    p.hdrOptions.hdrData = image::nameToPrimaries("BT709");
                }
                else
                {
                    _getHDR();
                }

                const auto& tags = p.videoData[0].layers[0].image->getTags();
                for (const auto& tag : tags)
                {
                    p.tagData[tag.first] = tag.second;
                }
            }

            // If we have a Video Rotation Metadata, extract its value from it.
            auto i = p.tagData.find("Video Rotation");
            float videoRotation = 0.F;
            if (i != p.tagData.end())
            {
                std::stringstream s(i->second);
                s >> videoRotation;
            }
            _setVideoRotation(videoRotation);

#ifndef __EMSCRIPTEN__  // \@wmrv2
            // \@bug: Apple (macOS Intel at least) is too slow and goes black.
#ifndef __APPLE__
            auto display = p.ui->uiTimeline->getDisplayOptions();
            display.hdr = p.hdrOptions;
            p.ui->uiTimeline->setDisplayOptions(display);
#else
#ifndef __x86_64__
            auto display = p.ui->uiTimeline->getDisplayOptions();
            display.hdr = p.hdrOptions;
            p.ui->uiTimeline->setDisplayOptions(display);
#endif
#endif

            if (!p.displayOptions.empty() && p.displayOptions[0].normalize.enabled)
            {
                i = p.tagData.find("Autonormalize Minimum");
                if (i != p.tagData.end())
                {
                    std::stringstream s(i->second);
                    s >> p.displayOptions[0].normalize.minimum;
                }
                i = p.tagData.find("Autonormalize Maximum");
                if (i != p.tagData.end())
                {
                    std::stringstream s(i->second);
                    s >> p.displayOptions[0].normalize.maximum;
                }
            }
#endif // ! __EMSCRIPTEN__
        }

        void TimelineViewport::_setVideoRotation(float value) noexcept
        {
            TLRENDER_P();

            if (p.videoRotation == value)
                return;

            p.videoRotation = value;

            if (hasFrameView())
                _frameView();
        }

        math::Matrix4x4f TimelineViewport::_renderProjectionMatrix() const noexcept
        {
            TLRENDER_P();

            const math::Size2i& viewportSize = getViewportSize();
            const math::Size2i& renderSize = getRenderSize();


            if (p.frameView && _getRotation() == 0.F)
                return math::ortho(
                    0.F, static_cast<float>(renderSize.w),
                    0.F, static_cast<float>(renderSize.h), -1.F, 1.F);

            const auto renderAspect = math::aspectRatio(renderSize);
            const auto viewportAspect = math::aspectRatio(viewportSize);

            math::Matrix4x4f renderMVP;
            math::Vector2f transformOffset;
            if (viewportAspect > 1.F)
            {
                transformOffset.x = renderSize.w / 2.F;
                transformOffset.y = renderSize.w / renderAspect / 2.F;
            }
            else
            {
                transformOffset.x = renderSize.h * renderAspect / 2.F;
                transformOffset.y = renderSize.h / 2.F;
            }

#ifdef __EMSCRIPTEN__
            return math::ortho(
                0.F, static_cast<float>(renderSize.w), 0.F,
                static_cast<float>(renderSize.h), -1.F, 1.F);
#else
            const auto outputDevice = App::app->outputDevice();
            if (!outputDevice)
                return math::ortho(
                    0.F, static_cast<float>(renderSize.w), 0.F,
                    static_cast<float>(renderSize.h), -1.F, 1.F);

            float scale = 1.0;
            const math::Size2i& deviceSize = outputDevice->getSize();
            if (viewportSize.isValid() && deviceSize.isValid())
            {
                scale *= deviceSize.w / static_cast<float>(viewportSize.w);
            }
            const math::Matrix4x4f& vm =
                math::translate(
                    math::Vector3f(p.viewPos.x * scale, p.viewPos.y * scale, 0.F)) *
                math::scale(
                    math::Vector3f(p.viewZoom * scale, p.viewZoom * scale, 1.F));
            const auto& rotateMatrix = math::rotateZ(_getRotation());
            const math::Matrix4x4f& centerMatrix = math::translate(
                math::Vector3f(-renderSize.w / 2, -renderSize.h / 2, 0.F));
            const math::Matrix4x4f& transformOffsetMatrix = math::translate(
                math::Vector3f(transformOffset.x, transformOffset.y, 0.F));

            const math::Matrix4x4f& pm = math::ortho(
                0.F, static_cast<float>(viewportSize.w), 0.F,
                static_cast<float>(viewportSize.h), -1.F, 1.F);

            // Calculate aspect-correct scale
            math::Matrix4x4f resizeScaleMatrix;

            if (!p.frameView)
            {
                float scaleX = static_cast<float>(viewportSize.w) /
                               static_cast<float>(renderSize.w);
                float scaleY = static_cast<float>(viewportSize.h) /
                               static_cast<float>(renderSize.h);

                resizeScaleMatrix =
                    math::scale(math::Vector3f(scaleX, scaleY, 1.0f));
            }
            renderMVP = pm * resizeScaleMatrix * vm * transformOffsetMatrix *
                        rotateMatrix * centerMatrix;

            return renderMVP; // correct
#endif
        }


        const math::Matrix4x4f
        TimelineViewport::projectionMatrix() const noexcept
        {
            TLRENDER_P();

            const auto& renderSize = getRenderSize();
            const auto renderAspect = math::aspectRatio(renderSize);
            const auto& viewportSize = getViewportSize();
            const auto viewportAspect = math::aspectRatio(viewportSize);

            math::Vector2f transformOffset;
            if (viewportAspect > 1.F)
            {
                transformOffset.x = renderSize.w / 2.F;
                transformOffset.y = renderSize.w / renderAspect / 2.F;
            }
            else
            {
                transformOffset.x = renderSize.h * renderAspect / 2.F;
                transformOffset.y = renderSize.h / 2.F;
            }

            const math::Matrix4x4f& vm =
                math::translate(math::Vector3f(p.viewPos.x, p.viewPos.y, 0.F)) *
                math::scale(math::Vector3f(p.viewZoom, p.viewZoom, 1.F));
            const auto& rotateMatrix = math::rotateZ(_getRotation());
            const math::Matrix4x4f& centerMatrix = math::translate(
                math::Vector3f(-renderSize.w / 2, -renderSize.h / 2, 0.F));
            const math::Matrix4x4f& transformOffsetMatrix = math::translate(
                math::Vector3f(transformOffset.x, transformOffset.y, 0.F));

            const math::Matrix4x4f& pm = math::ortho(
                0.F, static_cast<float>(viewportSize.w),
                0.F, static_cast<float>(viewportSize.h), -1.F, 1.F);
            return pm * vm * transformOffsetMatrix * rotateMatrix * centerMatrix;
        }

        math::Matrix4x4f TimelineViewport::_pixelMatrix() const noexcept
        {
            TLRENDER_P();

            const auto& renderSize = getRenderSize();
            const auto& viewportSize = getViewportSize();
            const auto renderAspect = math::aspectRatio(renderSize);
            const auto viewportAspect = math::aspectRatio(viewportSize);

            math::Vector2f transformOffset;
            if (viewportAspect > 1.F)
            {
                transformOffset.x = renderSize.w / 2.F;
                transformOffset.y = renderSize.w / renderAspect / 2.F;
            }
            else
            {
                transformOffset.x = renderSize.h * renderAspect / 2.F;
                transformOffset.y = renderSize.h / 2.F;
            }

            // Create transformation matrices
            math::Matrix4x4f translation =
                math::translate(math::Vector3f(-p.viewPos.x, -p.viewPos.y, 0.F));
            math::Matrix4x4f zoom = math::scale(
                math::Vector3f(1.F / p.viewZoom, 1.F / p.viewZoom, 1.F));
            const auto& rotation = math::rotateZ(-_getRotation());

            const math::Matrix4x4f tm = math::translate(
                math::Vector3f(renderSize.w / 2, renderSize.h / 2, 0.F));
            const math::Matrix4x4f to = math::translate(
                math::Vector3f(-transformOffset.x, -transformOffset.y, 0.F));
            // Combined transformation matrix
            const math::Matrix4x4f& vm = tm * rotation * to * zoom * translation;
            return vm;
        }

        void TimelineViewport::getPlaybackStats(
            double& fps, uint64_t& droppedFrames) noexcept
        {
            fps = Private::stats.fps;
            droppedFrames = Private::stats.droppedFrames;
        }

    } // namespace BACKEND_NAMESPACE

} // namespace mrv
