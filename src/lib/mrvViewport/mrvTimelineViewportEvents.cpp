// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

//
// Event handling for the TimelineViewport (mouse, pen/tablet and keyboard).
//
// Layout of this file:
//
//   * helpers (file local)
//   * voice over / link / laser helpers
//   * compare, scrub, selection and view navigation (drag handlers)
//   * per-event handlers: _handleMouse*(), _handlePen*(), _handleKeyboard()
//   * TimelineViewport::handle(), which only dispatches to the above
//

// #define DEBUG_EVENTS 1
// #define DEBUG_PEN 1

#include "mrvWidgets/mrViewer.h"

#include "mrvViewport/mrvTimelineViewport.h"

#include "mrvApp/mrvSettingsObject.h"

#ifdef VULKAN_BACKEND
#    include "mrvVk/mrvVkShape.h"
#endif

#ifdef OPENGL_BACKEND
#    include "mrvGL/mrvGLShape.h"
#endif

#ifdef WEBGPU_BACKEND
#    include "mrvWGPU/mrvWGPUShape.h"
#endif

#include "mrvFl/mrvTimelinePlayer.h"
#include "mrvFl/mrvLaserFadeData.h"

#include "mrvUI/mrvDesktop.h"

#include "mrvWidgets/mrvMultilineInput.h"
#include "mrvWidgets/mrvTooltip.h"

#ifdef MRV2_NETWORK
#    include "mrvNetwork/mrvTCP.h"
#endif

#include "mrvCore/mrvFile.h"
#include "mrvCore/mrvHotkey.h"
#include "mrvCore/mrvUtil.h"

#include <FL/filename.H>
#include <FL/Fl_Menu_Button.H>

#ifdef DEBUG_EVENTS
#    include <FL/names.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <memory>

// Voice over annotations need FFmpeg and are not available in the web build.
#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
#    define MRV2_VOICE_OVER 1
#endif

// Link shapes only exist in the Vulkan and OpenGL backends.
#if defined(VULKAN_BACKEND) || defined(OPENGL_BACKEND)
#    define MRV2_LINK_SHAPE 1
#endif

namespace
{
    const int kCrossSize = 10;

    const float kSpinTimeout = 0.025;
    const float kSpinSumX = 0.05;
    const float kSpinSumY = 0.05;
    const float kSpinMaxY = 2.0;
    const float kSpinMaxX = 1.0;

    const float kLaserFadeTimeout = 0.01;
    const float kLaserFade = 0.025;

    const float kVoiceTimeout = 1.0 / 30.0;

    // Zooming with RMB + Alt drag or the mouse wheel.
    const int kZoomDragStep = 8;
    const float kMinViewZoom = 0.01F;
    const float kMaxViewZoom = 120.F;

    // Step used by the gamma and saturation hotkeys.
    const float kColorStep = 0.1F;

    // Size (in render pixels) of the "accept" corner of the multiline text.
    const int kMultilineAcceptSize = 15;

    const char* kModule = "view";

} // namespace

namespace mrv
{

    namespace
    {
        template <typename T> inline int signOf(T value)
        {
            return (value > T(0)) - (value < T(0));
        }

        bool isDrawAction(ActionMode mode)
        {
            switch (mode)
            {
            case ActionMode::kArrow:
            case ActionMode::kCircle:
            case ActionMode::kDraw:
            case ActionMode::kErase:
            case ActionMode::kFilledCircle:
            case ActionMode::kFilledRectangle:
            case ActionMode::kFilledPolygon:
            case ActionMode::kPolygon:
            case ActionMode::kRectangle:
                return true;
            default:
                return false;
            }
        }

        //! Modes where the renderer draws a cursor that follows the mouse.
        inline bool hasDrawnCursor(ActionMode mode)
        {
            return mode != ActionMode::kScrub &&
                   mode != ActionMode::kSelection &&
                   mode != ActionMode::kText && mode != ActionMode::kRotate;
        }

        //! Modes where the pen size hotkeys apply.
        inline bool usesPenSize(ActionMode mode)
        {
            return mode != ActionMode::kScrub &&
                   mode != ActionMode::kSelection &&
                   mode != ActionMode::kText;
        }

        //! Which view gesture the pen barrel buttons are currently driving.
        enum class PenGesture
        {
            kNone,
            kPan,
            kZoom
        };
        PenGesture sPenGesture = PenGesture::kNone;

        //! True while an Alt key is held, as seen by key events.
        //! The Wayland pen driver does not refresh the modifier bits of
        //! Fl::e_state for pen events, so Fl::event_alt() can be stale.
        bool sAltKeyDown = false;

        inline bool isAltDown()
        {
            return Fl::event_alt() || sAltKeyDown;
        }

        //! Current event key, normalized for Wayland which reports capitals.
        inline unsigned eventKey()
        {
            unsigned rawkey = Fl::event_key();
#if defined(FLTK_USE_WAYLAND)
            if (rawkey >= 'A' && rawkey <= 'Z')
                rawkey = tolower(rawkey);
#endif
            return rawkey;
        }

        //! Multiplicative zoom change for a wheel / drag delta.
        //! A positive delta zooms out and a negative one zooms in, by the
        //! same amount.
        inline float zoomFactor(float delta, float speed)
        {
            const float factor = delta * speed;
            if (delta > 0)
                return 1.F / (1.F + factor);
            return 1.F - factor;
        }

        inline float clampZoom(float zoom)
        {
            return std::clamp(zoom, kMinViewZoom, kMaxViewZoom);
        }

        //! Change a gamma/saturation style slider and run its callback.
        template <typename Widget>
        void stepValue(
            Widget* widget, const float delta,
            const float minValue = std::numeric_limits<float>::lowest())
        {
            const float value = static_cast<float>(widget->value()) + delta;
            widget->value(std::max(minValue, value));
            widget->do_callback();
        }

        void changePenSize(const int delta)
        {
            auto settings = App::app->settings();
            std_any value = settings->getValue<std::any>(kPenSize);
            const int size = std_any_empty(value) ? 12 : std_any_cast<int>(value);
            settings->setValue(kPenSize, size + delta);
        }

        //! Convert a mouse position from raster space (Y-down) to the space
        //! the multiline text widget (its pts and box) lives in.  The
        //! WebGPU annotation space is Y-up, so flip Y around the render
        //! height.  Other backends are unchanged.
        inline math::Vector2i multilinePos(
            const math::Vector2i& raster, [[maybe_unused]] const int renderHeight)
        {
#if defined(WEBGPU_BACKEND)
            return math::Vector2i(raster.x, renderHeight - raster.y);
#else
            return raster;
#endif
        }

        //! True if pos is in the top left "accept" corner of a text box.
        template <typename Box, typename Vector>
        inline bool isInAcceptCorner(const Box& box, const Vector& pos)
        {
#if defined(VULKAN_BACKEND)
            return (pos.x >= box.min.x &&
                    pos.x <= box.min.x + kMultilineAcceptSize &&
                    pos.y >= box.min.y &&
                    pos.y <= box.min.y + kMultilineAcceptSize);
#elif defined(WEBGPU_BACKEND)
    // WebGPU annotation space is Y-up: the top of the box is max.y.
            return (pos.x >= box.min.x &&
                    pos.x <= box.min.x + kMultilineAcceptSize &&
                    pos.y <= box.max.y &&
                    pos.y >= box.max.y - kMultilineAcceptSize);
#elif defined(OPENGL_BACKEND)
            return false; // we use Fl_Widgets, not custom text drawings.
#endif
        }

    } // namespace


    namespace BACKEND_NAMESPACE
    {
        namespace
        {
#if defined(VULKAN_BACKEND)
            using LinkShape = VKLinkShape;
#elif defined(OPENGL_BACKEND)
            using LinkShape = GLLinkShape;
#elif defined(WEBGPU_BACKEND)
            using LinkShape = WGPULinkShape;
#endif

            void link_open_cb(
                Fl_Menu_*, [[maybe_unused]] tl::draw::Shape* shape)
            {
#ifdef MRV2_LINK_SHAPE
                if (auto* link = dynamic_cast<LinkShape*>(shape))
                    link->open();
#endif
            }

            void link_edit_cb(
                Fl_Menu_*, [[maybe_unused]] tl::draw::Shape* shape)
            {
#ifdef MRV2_LINK_SHAPE
                if (auto* link = dynamic_cast<LinkShape*>(shape))
                    link->edit();
#endif
            }

            void link_delete_cb(Fl_Menu_*, TimelineViewport* view)
            {
                view->linkDelete();
            }

            void voice_over_delete_cb(Fl_Menu_*, TimelineViewport* view)
            {
                view->voiceOverDelete();
            }

            void voice_over_clear_cb(Fl_Menu_*, TimelineViewport* view)
            {
                view->voiceOverClear();
            }

            void voice_over_append_cb(Fl_Menu_*, TimelineViewport* view)
            {
                view->voiceOverAppend();
            }

            void record_mouse_position_cb(TimelineViewport* view)
            {
                view->recordMousePosition();
            }

            void play_mouse_position_cb(TimelineViewport* view)
            {
                view->playMousePosition();
            }

            void handleViewSpinning_cb(TimelineViewport* t) noexcept
            {
                t->handleViewSpinning();
            }

            //! (Re)start a voice over timeout without ever having two chains
            //! of the same timeout running at once.
            void restartVoiceTimeout(
                Fl_Timeout_Handler callback, TimelineViewport* view)
            {
                Fl::remove_timeout(callback, view);
                Fl::add_timeout(kVoiceTimeout, callback, view);
            }

            //! Find the link shape of an annotation under a raster position.
            template <typename AnnotationPtr>
            std::shared_ptr<tl::draw::Shape> findLinkShapeAt(
                [[maybe_unused]] const AnnotationPtr& annotation,
                [[maybe_unused]] const math::Vector2f& pos,
                [[maybe_unused]] const float scale)
            {
#ifdef MRV2_LINK_SHAPE
                if (!annotation)
                    return nullptr;

                for (const auto& shape : annotation->shapes)
                {
                    auto* link = dynamic_cast<LinkShape*>(shape.get());
                    if (link && math::contains(link->getBBox(scale), pos))
                        return shape;
                }
#endif
                return nullptr;
            }

            //! Text shown in the tooltip of a link.
            std::string linkLabel(
                [[maybe_unused]] const std::shared_ptr<tl::draw::Shape>& shape)
            {
#if defined(MRV2_LINK_SHAPE) && !defined(__EMSCRIPTEN__)
                if (auto* link = dynamic_cast<LinkShape*>(shape.get()))
                    return link->title.empty() ? link->url : link->title;
#endif
                return std::string();
            }

#ifdef MRV2_VOICE_OVER
            //! Find the voice over button under a raster position.
            template <typename Player>
            std::shared_ptr<voice::VoiceOver> findVoiceOverAt(
                const Player& player, const math::Vector2f& pos,
                const float scale)
            {
                for (auto& annotation : player->getVoiceAnnotations())
                {
                    for (auto& voice : annotation->voices)
                    {
                        if (math::contains(voice->getBBox(scale), pos))
                            return voice;
                    }
                }
                return nullptr;
            }

            inline bool isVoiceOverActive(voice::RecordStatus status)
            {
                return status == voice::RecordStatus::Recording ||
                       status == voice::RecordStatus::Playing;
            }
#endif
        } // namespace

        // ---------------------------------------------------------------
        // Annotation helpers (link and voice over)
        // ---------------------------------------------------------------

        void TimelineViewport::linkDelete()
        {
            TLRENDER_P();

            if (!currentLink || !p.player)
                return;

            auto annotation = p.player->getAnnotation();
            if (!annotation)
                return;

            annotation->shapes.erase(
                std::remove_if(
                    annotation->shapes.begin(), annotation->shapes.end(),
                    [this](const std::shared_ptr<tl::draw::Shape>& a)
                    { return a == currentLink; }),
                annotation->shapes.end());

            currentLink.reset();

            if (annotation->shapes.empty())
                p.player->removeAnnotation(annotation);

            redrawWindows();
        }

        void TimelineViewport::voiceOverDelete()
        {
#ifdef MRV2_VOICE_OVER
            TLRENDER_P();

            if (!currentVoiceOver || !p.player)
                return;

            auto annotation = p.player->getVoiceAnnotation();
            if (!annotation)
                return;

            annotation->voices.erase(
                std::remove_if(
                    annotation->voices.begin(), annotation->voices.end(),
                    [this](const std::shared_ptr<voice::VoiceOver>& a)
                    { return a == currentVoiceOver; }),
                annotation->voices.end());

            currentVoiceOver.reset();

            if (annotation->voices.empty())
                p.player->removeAnnotation(annotation);

            redrawWindows();
#endif
        }

        void TimelineViewport::voiceOverClear()
        {
#ifdef MRV2_VOICE_OVER
            if (!currentVoiceOver)
                return;

            currentVoiceOver->clear();
            redrawWindows();
#endif
        }

        void TimelineViewport::voiceOverAppend()
        {
#ifdef MRV2_VOICE_OVER
            if (!currentVoiceOver)
                return;

            currentVoiceOver->appendRecording();
            redrawWindows();

            restartVoiceTimeout(
                (Fl_Timeout_Handler)record_mouse_position_cb, this);
#endif
        }

        void TimelineViewport::recordMousePosition()
        {
#ifdef MRV2_VOICE_OVER
            if (!currentVoiceOver)
                return;

            currentVoiceOver->appendMouseData(currentMouseData);
            redrawWindows();

            if (currentVoiceOver->getStatus() == voice::RecordStatus::Recording)
            {
                Fl::repeat_timeout(
                    kVoiceTimeout, (Fl_Timeout_Handler)record_mouse_position_cb,
                    this);
            }
#endif
        }

        void TimelineViewport::playMousePosition()
        {
#ifdef MRV2_VOICE_OVER
            if (!currentVoiceOver)
                return;

            currentVoiceOver->tick();
            redrawWindows();

            if (currentVoiceOver->getStatus() == voice::RecordStatus::Playing)
            {
                Fl::repeat_timeout(
                    kVoiceTimeout, (Fl_Timeout_Handler)play_mouse_position_cb,
                    this);
            }
            else
            {
                // This is mainly needed on macOS to refresh the RtAudio pointer
                // in CoreAudio.
                auto files = _p->ui->app->filesModel();
                files->forceA(files->observeAIndex()->get());
            }
#endif
        }

        void TimelineViewport::_startVoiceRecording(
            const std::shared_ptr<voice::VoiceOver> voice)
        {
#ifdef MRV2_VOICE_OVER
            TLRENDER_P();

            p.mousePos = _getFocus();
            currentMouseData.pos = _getRasterf();
            currentVoiceOver = voice;

            voice->clear();
            voice->startRecording();
            restartVoiceTimeout(
                (Fl_Timeout_Handler)record_mouse_position_cb, this);
            redrawWindows();
#endif
        }

        void TimelineViewport::_stopVoiceRecording(
            const std::shared_ptr<voice::VoiceOver> voice)
        {
#ifdef MRV2_VOICE_OVER
            voice->stopRecording();
            currentVoiceOver.reset();
            redrawWindows();
#endif
        }

        void TimelineViewport::_stopVoicePlaying(
            const std::shared_ptr<voice::VoiceOver> voice)
        {
#ifdef MRV2_VOICE_OVER
            voice->stopPlaying();
            currentVoiceOver.reset();
            redrawWindows();
#endif
        }

        void TimelineViewport::_stopVoiceRecording()
        {
#ifdef MRV2_VOICE_OVER
            TLRENDER_P();

            if (!p.player)
                return;

            for (auto& annotation : p.player->getVoiceAnnotations())
            {
                for (auto& voice : annotation->voices)
                    _stopVoiceRecording(voice);
            }
#endif
        }

        void TimelineViewport::_stopVoicePlaying()
        {
#ifdef MRV2_VOICE_OVER
            TLRENDER_P();

            if (!p.player)
                return;

            for (auto& annotation : p.player->getVoiceAnnotations())
            {
                for (auto& voice : annotation->voices)
                    _stopVoicePlaying(voice);
            }
#endif
        }

        //! This callback must be part of TimelineViewport as CommandInterpreter
        //! will call it.
        void TimelineViewport::laserFade_cb(LaserFadeData* data)
        {
            MyViewport* view = data->view;
            view->laserFade(data);
        }

        void TimelineViewport::laserFade(LaserFadeData* data)
        {
            auto shape = data->shape;
            shape->fade -= kLaserFade;

            if (shape->fade > 0.F)
            {
                Fl::repeat_timeout(
                    kLaserFadeTimeout, (Fl_Timeout_Handler)laserFade_cb, data);
                redrawWindows();
                return;
            }

            // The laser stroke has faded out completely.  Remove the shape
            // and the callback data, whatever else happens.
            Fl::remove_timeout((Fl_Timeout_Handler)laserFade_cb, data);

            data->annotation->remove(shape);
            if (data->annotation->empty())
            {
                if (auto player = getTimelinePlayer())
                {
                    player->removeAnnotation(data->annotation);
                    updateUndoRedoButtons();
                }
            }
            delete data;

            redrawWindows();
        }

        void TimelineViewport::redrawWindows() const
        {
            _p->ui->uiView->redraw();
            if (_p->ui->uiSecondary && _p->ui->uiSecondary->window()->visible())
            {
                MyViewport* view = _p->ui->uiSecondary->viewport();
                view->redraw();
            }
        }

        //! Size multiplier of the voice over / link buttons for the current
        //! zoom and display scale.
        float TimelineViewport::_getButtonScale() noexcept
        {
            TLRENDER_P();

            const auto renderSize = getRenderSize();
            const float scale = renderSize.w * 6 / 4096.0F / p.viewZoom / 2 *
                                pixels_per_unit();
            return std::clamp(scale, 1.F, 10.F);
        }

        void TimelineViewport::_storePlaybackMode() noexcept
        {
            TLRENDER_P();

            p.playbackMode = p.player ? p.player->playback()
                                      : timeline::Playback::Stop;
        }

        // ---------------------------------------------------------------
        // Wayland pen pan / zoom helpers
        //
        // Barrel buttons (Fl_Wayland_Pen_Driver):
        //   BUTTON1 = BTN_STYLUS  -> pan (like the middle mouse button)
        //   BUTTON0/1/2 = BTN_STYLUS2 -> Alt + BUTTON1/2/3 zooms
        //                                (like Alt + RMB)
        // The driver sends no mouse fallback for barrel buttons, so only the
        // pen state is looked at: Fl::e_state mouse bits can be stale.
        // ---------------------------------------------------------------

        bool TimelineViewport::_isPenMiddlePanActive() const noexcept
        {
#if FLTK_HAVE_PEN_SUPPORT
            return Fl::Pen::event_state(Fl::Pen::State::BUTTON1);
#else
            return false;
#endif
        }

        bool TimelineViewport::_isPenAltZoomActive() const noexcept
        {
#if FLTK_HAVE_PEN_SUPPORT
            return isAltDown() &&
                Fl::Pen::event_state(Fl::Pen::State::BUTTON2 |
                                     Fl::Pen::State::BUTTON1 |
                                     Fl::Pen::State::BUTTON0);
#else
            return false;
#endif
        }

        //! Anchor a pan / zoom gesture at the current pen position.
        void TimelineViewport::_beginPenViewGesture() noexcept
        {
            TLRENDER_P();
            p.mousePos = _getFocus();
            p.mousePress = p.mousePos;
            p.viewPosMousePress = p.viewPos;
            p.last_x = p.event_x;
            _storePlaybackMode();
        }

        int TimelineViewport::_handlePenAltZoom() noexcept
        {
            TLRENDER_P();

            const float speed = _getZoomSpeedValue() / 4.0F / kZoomDragStep;
            const int dx = p.last_x - p.event_x;
            if (std::abs(dx) < kZoomDragStep)
                return 1;

            p.last_x = p.event_x;

            const float zoom = clampZoom(viewZoom() * zoomFactor(dx, speed));
            setViewZoom(zoom, p.mousePress);
            updateCoords();
            redrawWindows();
            return 1;
        }

        //! Run the pan / zoom gesture selected by the barrel buttons, if any.
        //! Works while hovering as well as while touching.  The gesture is
        //! anchored whenever it starts (button or Alt pressed), so the view
        //! never jumps from a stale anchor.  Returns 0 if no gesture is
        //! active.
        int TimelineViewport::_handlePenViewGesture() noexcept
        {
            PenGesture gesture = PenGesture::kNone;
            if (_isPenAltZoomActive())
                gesture = PenGesture::kZoom;
            else if (_isPenMiddlePanActive())
                gesture = PenGesture::kPan;

            if (gesture != sPenGesture)
            {
#ifdef DEBUG_PEN
                LOG_INFO(
                    "pen gesture " << (int)sPenGesture << " -> " << (int)gesture
                                   << " alt=" << isAltDown() << " fl_alt="
                                   << Fl::event_alt() << " key_alt="
                                   << sAltKeyDown);
#endif
                sPenGesture = gesture;
                if (gesture != PenGesture::kNone)
                    _beginPenViewGesture();
            }

            switch (gesture)
            {
            case PenGesture::kPan:
                return _handleDragMiddleMouseButton();
            case PenGesture::kZoom:
                return _handlePenAltZoom();
            default:
                return 0;
            }
        }

        //! Barrel button pressed / released.
        int TimelineViewport::_handlePenButton(const bool pressed)
        {
            TLRENDER_P();

            // (Re)start or stop the gesture right at the button event.
            _handlePenViewGesture();

            if (!pressed && sPenGesture == PenGesture::kNone)
            {
                p.lastCursor = FL_CURSOR_NONE;
                _updateCursor();
            }
            return 1;
        }

        // ---------------------------------------------------------------
        // Compare (wipe / overlay)
        // ---------------------------------------------------------------

        int TimelineViewport::_handleCompareOverlay() noexcept
        {
            TLRENDER_P();

            if (!Fl::event_alt())
                return 0;

            p.compareOptions.overlay = p.event_x / (float)w();
            App::app->filesModel()->setCompareOptions(p.compareOptions);
            return 1;
        }

        int TimelineViewport::_handleCompareWipe() noexcept
        {
            TLRENDER_P();

            if (Fl::event_alt())
            {
                const math::Vector2f pos = _getRasterf();
                const auto& renderSize = getRenderSize();

                p.compareOptions.wipeCenter.x = pos.x / renderSize.w;
                p.compareOptions.wipeCenter.y = 1.0F - pos.y / renderSize.h;
            }
            else if (Fl::event_shift())
            {
                p.compareOptions.wipeRotation = p.event_x / (float)w() * 360.F;
            }
            else
            {
                return 0;
            }

            App::app->filesModel()->setCompareOptions(p.compareOptions);
            redrawWindows();
            return 1;
        }

        //! Handle a left mouse push or drag in a compare mode that uses it.
        int TimelineViewport::_handleCompare() noexcept
        {
            switch (_p->compareOptions.mode)
            {
            case timeline::CompareMode::Wipe:
                return _handleCompareWipe();
            case timeline::CompareMode::Overlay:
                return _handleCompareOverlay();
            default:
                return 0;
            }
        }

        // ---------------------------------------------------------------
        // Left mouse button: push, drag, selection
        // ---------------------------------------------------------------

        int TimelineViewport::_hitSelectedCorner(const math::Vector2f& r)
        {
            TLRENDER_P();
            math::Vector2f min, max;
            if (!_getSelectedShapeBBox(min, max))
                return -1;

            // Tolerance in device pixels -> raster units.
            const float tol = (12.F * const_cast<TimelineViewport*>(this)->pixels_per_unit())
                              / p.viewZoom;

            const math::Vector2f c[4] = {
                {min.x, min.y},
                {max.x, min.y},
                {max.x, max.y},
                {min.x, max.y}};

            int best = -1;
            float bestD2 = tol * tol;
            for (int i = 0; i < 4; ++i)
            {
                const float dx = r.x - c[i].x, dy = r.y - c[i].y;
                const float d2 = dx * dx + dy * dy;
                if (d2 <= bestD2) { bestD2 = d2; best = i; }
            }
            return best;
        }

        int TimelineViewport::_handlePushLeftMouseButton() noexcept
        {
            TLRENDER_P();

            _storePlaybackMode();

            if (const int ret = _handleCompare())
                return ret;

            if (Fl::event_shift() || p.actionMode == ActionMode::kSelection)
            {
                if (!mrv::feature_needs_solo_or_later())
                    return 0;

                p.lastEvent = FL_DRAG;
                p.mousePos = _getFocus();
                math::Vector2i pos = _getRaster();

                _clampSelectionArea(pos);
                p.selectionAnchor = pos;

                math::Box2i area;
                area.min = pos;
                area.max = pos;
                setSelectionArea(area);
                redrawWindows();

                return 1;
            }

            if (p.actionMode == ActionMode::kScrub ||
                p.actionMode == ActionMode::kRotate)
            {
                if (!p.isScrubbing && p.player &&
                    p.actionMode == ActionMode::kScrub)
                {
                    p.isScrubbing = true;
                    p.player->setPlayback(
                        timeline::Playback::Stop, p.isScrubbing);
                }

                p.lastEvent = FL_PUSH;
                return 1;
            }

            if (p.actionMode == ActionMode::kVoice)
                return _handleVoicePush();

            if (p.actionMode == ActionMode::kManipulator)
            {
                if (!p.player)
                    return 0;

                if (p.selectedShape)
                {
                    const auto r = _getRasterf();
                    p.activeCorner = _hitSelectedCorner(r);
                    if (p.activeCorner >= 0)
                    {
                        math::Vector2f min, max;
                        _getSelectedShapeBBox(min, max);
                        const math::Vector2f c[4] = {
                            {min.x, min.y},
                            {max.x, min.y},
                            {max.x, max.y},
                            {min.x, max.y}};
                        p.resizeCorner = c[p.activeCorner];
                        p.resizeAnchor = c[(p.activeCorner + 2) % 4];   // opposite corner stays fixed
                        p.beforeShape = p.selectedShape->clone();       // reference for scaling
                        return 1;
                    }
                }

                auto currentTime = p.player->currentTime();
                const auto annotations = p.player->getAllAnnotations();

                const auto mvp = projectionMatrix();


                auto hit = _pickShape(Fl::event_x(), Fl::event_y(), mvp,
                                      currentTime, annotations);
                if (hit.shape) {
                    p.activeCorner = -1;
#ifdef VULKAN_BACKEND
                    if (auto s = std::dynamic_pointer_cast<VKTextShape>(p.selectedShape))
                    {
                        p.multilineText = s;
                        s->editing = true;
                        redrawWindows();
                        return 1;
                    }
#endif
                    p.selectedShape = hit.shape;
                    p.beforeShape = p.selectedShape->clone();
                }
                else
                {
                    p.selectedShape.reset();
                    p.beforeShape.reset();
                }
                redrawWindows();
                return 1;
            }

            return _handlePushLeftMouseButtonShapes();
        }

        int TimelineViewport::_handleVoicePush() noexcept
        {
#ifdef MRV2_VOICE_OVER
            TLRENDER_P();

            if (!p.player)
                return 0;

            // A voice over that is neither recording nor playing is not
            // "current" any more.  Forgetting it here avoids a stale pointer
            // (left by the popup menu or a finished playback) preventing the
            // creation of new voice overs.
            if (currentVoiceOver &&
                !isVoiceOverActive(currentVoiceOver->getStatus()))
            {
                currentVoiceOver.reset();
            }

            p.mousePos = _getFocus();
            const auto pos = _getRasterf();
            const float scale = _getButtonScale();

            // Click on an existing voice over button?
            if (auto voice = findVoiceOverAt(p.player, pos, scale))
            {
                // Mark annotations as unsaved so if the user hits Esc it will
                // not pop it out of the program.
                App::unsaved_annotations = true;

                switch (voice->getStatus())
                {
                case voice::RecordStatus::Stopped:
                    _startVoiceRecording(voice);
                    break;
                case voice::RecordStatus::Recording:
                    _stopVoiceRecording(voice);
                    break;
                case voice::RecordStatus::Saved:
                    voice->startPlaying();
                    currentVoiceOver = voice;
                    restartVoiceTimeout(
                        (Fl_Timeout_Handler)play_mouse_position_cb, this);
                    break;
                case voice::RecordStatus::Playing:
                    _stopVoicePlaying(voice);
                    break;
                default:
                    return 0;
                }
                redrawWindows();
                return 1;
            }

            // Pressing the mouse while recording is part of the recording.
            if (currentVoiceOver)
            {
                if (currentVoiceOver->getStatus() ==
                    voice::RecordStatus::Recording)
                {
                    currentMouseData.pressed = true;
                    redrawWindows();
                }
                return 1;
            }

            // Do not create a new annotation if one is recording or playing.
            for (auto& annotation : p.player->getVoiceAnnotations())
            {
                for (auto& voice : annotation->voices)
                {
                    const auto status = voice->getStatus();
                    if (status != voice::RecordStatus::Saved &&
                        status != voice::RecordStatus::Stopped)
                        return 0;
                }
            }

            bool allFrames = false;
            auto annotation = p.player->createVoiceAnnotation(pos, allFrames);
            if (!annotation || annotation->voices.empty())
                return 0;

            _startVoiceRecording(annotation->voices.back());
            return 1;
#else
            return 0;
#endif
        }

        int TimelineViewport::_handleDragLeftMouseButton() noexcept
        {
            TLRENDER_P();

            if (const int ret = _handleCompare())
                return ret;

            const bool rotateEnvMap =
                p.actionMode == ActionMode::kRotate && _isEnvironmentMap();

            if (p.actionMode == ActionMode::kScrub || rotateEnvMap)
            {
                p.lastEvent = FL_DRAG;

                if (Fl::event_shift())
                {
                    if (_isEnvironmentMap())
                    {
                        // Shift + drag changes the focal length.
                        const auto pos = _getFocus();
                        const int dx = pos.x - p.mousePress.x;
                        auto o = p.environmentMapOptions;
                        o.focalLength += dx * _getZoomSpeedValue();
                        p.mousePress = pos;
                        setEnvironmentMapOptions(o);
                        return 1;
                    }

                    if (!mrv::feature_needs_solo_or_later())
                        return 0;
                    return _handleDragSelection();
                }

                p.isScrubbing = true;
                if (Fl::event_alt())
                {
                    const float multiplier =
                        p.ui->uiPrefs->AltScrubbingSensitivity->value();
                    scrub(multiplier);
                }
                else
                {
                    scrub();
                }
                return 1;
            }

            if (Fl::event_shift() || p.actionMode == ActionMode::kSelection)
                return _handleDragSelection();

            // Drawing.
            auto player = getTimelinePlayer();
            if (!player || !player->getAnnotation())
                return 0;

            if (isDrawAction(p.actionMode) && !p.showAnnotations)
                p.showAnnotations = true;

            if (p.actionMode != ActionMode::kManipulator)
                return _handleDragLeftMouseButtonShapes();

            if (p.activeCorner >= 0)
            {
                const auto r = _getRasterf();
#ifdef VULKAN_BACKEND
                auto path   = std::dynamic_pointer_cast<VKPathShape>(p.selectedShape);
                auto before = std::dynamic_pointer_cast<VKPathShape>(p.beforeShape);
#elif OPENGL_BACKEND
                auto path   = std::dynamic_pointer_cast<GLPathShape>(p.selectedShape);
                auto before = std::dynamic_pointer_cast<GLPathShape>(p.beforeShape);
#elif WEBGPU_BACKEND
                auto path   = std::dynamic_pointer_cast<WGPUPathShape>(p.selectedShape);
                auto before = std::dynamic_pointer_cast<WGPUPathShape>(p.beforeShape);
#endif
#ifdef VULKAN_BACKEND
                // Circles and ellipses: scale the ellipse's box about the
                // fixed (opposite) corner, exactly like path points are.
                {
                    auto circle = std::dynamic_pointer_cast<VKCircleShape>(
                        p.selectedShape);
                    auto circleBefore = std::dynamic_pointer_cast<VKCircleShape>(
                        p.beforeShape);
                    if (circle && circleBefore)
                    {
                        const auto& a = p.resizeAnchor;
                        const auto& c = p.resizeCorner;
                        const float dx = c.x - a.x, dy = c.y - a.y;
                        const float sx =
                            std::abs(dx) > 1e-3F ? (r.x - a.x) / dx : 1.F;
                        const float sy =
                            std::abs(dy) > 1e-3F ? (r.y - a.y) / dy : 1.F;

                        // Box of the ellipse before the resize.
                        const float x0 = circleBefore->center.x - circleBefore->radius;
                        const float x1 = circleBefore->center.x + circleBefore->radius;
                        const float y0 = circleBefore->center.y - circleBefore->radiusY;
                        const float y1 = circleBefore->center.y + circleBefore->radiusY;

                        // Scaled box (a negative scale flips it, which is fine).
                        const float nx0 = a.x + (x0 - a.x) * sx;
                        const float nx1 = a.x + (x1 - a.x) * sx;
                        const float ny0 = a.y + (y0 - a.y) * sy;
                        const float ny1 = a.y + (y1 - a.y) * sy;

                        const double minRadius = circle->pen_size / 2;
                        circle->center.x = (nx0 + nx1) * 0.5F;
                        circle->center.y = (ny0 + ny1) * 0.5F;
                        circle->radius =
                            std::max<double>(std::abs(nx1 - nx0) * 0.5, minRadius);
                        circle->radiusY =
                            std::max<double>(std::abs(ny1 - ny0) * 0.5, minRadius);
                        redrawWindows();
                        return 1;
                    }
                }
#endif
                if (!path || !before) return 0;

                const auto& a = p.resizeAnchor;
                const auto& c = p.resizeCorner;
                const float dx = c.x - a.x, dy = c.y - a.y;
                const float sx = std::abs(dx) > 1e-3F ? (r.x - a.x) / dx : 1.F;
                const float sy = std::abs(dy) > 1e-3F ? (r.y - a.y) / dy : 1.F;

                for (size_t i = 0; i < path->pts.size(); ++i)
                {
                    path->pts[i].x = a.x + (before->pts[i].x - a.x) * sx;
                    path->pts[i].y = a.y + (before->pts[i].y - a.y) * sy;
                }
                redrawWindows();
                return 1;
            }


#ifdef VULKAN_BACKEND
            const auto path =
                std::dynamic_pointer_cast<VKPathShape>(p.selectedShape);
#endif

#ifdef OPENGL_BACKEND
            const auto path =
                std::dynamic_pointer_cast<GLPathShape>(p.selectedShape);
#endif

#ifdef WEBGPU_BACKEND
            const auto path =
                std::dynamic_pointer_cast<WGPUPathShape>(p.selectedShape);
#endif

            const auto pos = _getFocus();
            const int dx = pos.x - p.mousePress.x;
            const int dy = pos.y - p.mousePress.y;
            p.mousePress = pos;

            if (!path)
            {
#ifdef VULKAN_BACKEND
                const auto s =
                    std::dynamic_pointer_cast<VKCircleShape>(p.selectedShape);
#endif

#ifdef OPENGL_BACKEND
                const auto s =
                    std::dynamic_pointer_cast<GLCircleShape>(p.selectedShape);
#endif

#ifdef WEBGPU_BACKEND
                const auto s =
                    std::dynamic_pointer_cast<WGPUCircleShape>(p.selectedShape);
#endif
                if (!s)
                    return 0;
                s->center.x += dx / p.viewZoom;
                s->center.y += dy / p.viewZoom;
                redrawWindows();
                return 1;
            }
            else
            {
                for (auto& pnt : path->pts)
                {
                    pnt.x += dx / p.viewZoom;
                    pnt.y += dy / p.viewZoom;
                }
                redrawWindows();
                return 1;
            }

            return _handleDragLeftMouseButtonShapes();
        }

        int TimelineViewport::_handleDragSelection() noexcept
        {
            TLRENDER_P();

            p.lastEvent = FL_DRAG;
            p.mousePos = _getFocus();
            math::Vector2i pos = _getRaster();

            _clampSelectionArea(pos);

            math::Box2i area = p.selection;
            area.min = p.selectionAnchor;
            area.max = pos;

            setSelectionArea(area);
            redrawWindows();

            return 1;
        }

        void TimelineViewport::_clampSelectionArea(
            math::Vector2i& pos) const noexcept
        {
            const auto renderSize = getRenderSize();

            pos.x = std::min(std::max(pos.x, 0), renderSize.w - 1);
            pos.y = std::min(std::max(pos.y, 0), renderSize.h - 1);
        }

        // ---------------------------------------------------------------
        // Middle mouse button (and Ctrl + left): pan / rotate the view
        // ---------------------------------------------------------------

        void TimelineViewport::handleViewSpinning() noexcept
        {
            TLRENDER_P();

            // Slow the spin down by one step.  Returns true while spinning.
            const auto decay = [](auto& value, const float step)
            {
                if (value >= step)
                {
                    value -= step;
                    return true;
                }
                if (value <= -step)
                {
                    value += step;
                    return true;
                }
                value = 0;
                return false;
            };

            const bool changedX = decay(p.viewSpin.x, kSpinSumX);
            const bool changedY = decay(p.viewSpin.y, kSpinSumY);

            if (changedX || changedY)
            {
                _updateViewRotation(p.viewSpin);
                Fl::repeat_timeout(
                    kSpinTimeout, (Fl_Timeout_Handler)handleViewSpinning_cb,
                    this);
            }
        }

        int TimelineViewport::_handleDragMiddleMouseButton() noexcept
        {
            TLRENDER_P();

            set_cursor(FL_CURSOR_MOVE);

            const bool rotating =
                p.actionMode == ActionMode::kRotate ||
                (p.actionMode == ActionMode::kScrub && _isEnvironmentMap());

            if (!rotating)
            {
                // Pan the view.
                math::Vector2i pos;
                pos.x = p.viewPosMousePress.x + (p.mousePos.x - p.mousePress.x);
                pos.y = p.viewPosMousePress.y + (p.mousePos.y - p.mousePress.y);
                setViewPosAndZoom(pos, p.viewZoom);
                return 1;
            }

            p.lastEvent = FL_DRAG;

            const auto pos = _getFocus();
            const float speed = _getZoomSpeedValue();

            // If the user reverses direction, restart from this point so the
            // view does not jump.
            bool changed = false;
            const int dx = pos.x - p.mousePress.x;
            if (p.rotDir.x != 0 && signOf(dx) != signOf(p.rotDir.x))
            {
                p.rotDir.x = 0;
                p.mousePress.x = pos.x;
                changed = true;
            }

            if (Fl::event_shift())
            {
                // Shift + drag changes the focal length.
                if (changed)
                    return 1;

                auto o = p.environmentMapOptions;
                o.focalLength += dx * speed;
                p.mousePress = pos;
                setEnvironmentMapOptions(o);
                return 1;
            }

            const int dy = pos.y - p.mousePress.y;
            if (p.rotDir.y != 0 && signOf(dy) != signOf(p.rotDir.y))
            {
                p.rotDir.y = 0;
                p.mousePress.y = pos.y;
                changed = true;
            }

            if (changed)
                return 1;

            const auto viewportSize = getViewportSize();

            // x takes dy changes while y takes dx changes.
            const float spinX = double(-dy * speed) / viewportSize.h * 2;
            const float spinY = double(dx * speed) / viewportSize.w * 2;

            if (p.environmentMapOptions.spin)
            {
                p.viewSpin.x =
                    std::clamp(p.viewSpin.x + spinX, -kSpinMaxX, kSpinMaxX);
                p.viewSpin.y =
                    std::clamp(p.viewSpin.y + spinY, -kSpinMaxY, kSpinMaxY);

                if (!Fl::has_timeout(
                        (Fl_Timeout_Handler)handleViewSpinning_cb, this))
                {
                    Fl::add_timeout(
                        kSpinTimeout, (Fl_Timeout_Handler)handleViewSpinning_cb,
                        this);
                }
            }
            else
            {
                p.viewSpin.x = spinX;
                p.viewSpin.y = spinY;
                _updateViewRotation(p.viewSpin);
            }

            return 1;
        }

        void
        TimelineViewport::_updateViewRotation(const math::Vector2f& spin) noexcept
        {
            TLRENDER_P();

            auto o = p.environmentMapOptions;

            math::Vector2f rot;
            rot.x = o.rotateX + spin.x;
            rot.y = o.rotateY + spin.y;

            // Wrap around horizontally.
            if (rot.y > 180.0F)
                rot.y = -180.F - (180.F - rot.y);
            else if (rot.y < -180.0F)
                rot.y = 180.F - (-180.F - rot.y);

            // Stop at the poles.
            if (rot.x > 90.0F)
            {
                rot.x = 90.F;
                p.mousePress = _getFocus();
            }
            else if (rot.x < -90.0F)
            {
                rot.x = -90.F;
                p.mousePress = _getFocus();
            }

            o.rotateX = rot.x;
            o.rotateY = rot.y;

            setEnvironmentMapOptions(o);
            redrawWindows();
        }

        void TimelineViewport::_updatePixelBar() noexcept
        {
            if (_shouldUpdatePixelBar())
                updatePixelBar();
        }

        // ---------------------------------------------------------------
        // Popup menus and link tooltip
        // ---------------------------------------------------------------

        int TimelineViewport::_popupRMBMenu() noexcept
        {
            TLRENDER_P();

            Fl_Group::current(0);
            p.popupMenu = new Fl_Menu_Button(0, 0, 0, 0);
            p.popupMenu->textsize(14);
            p.popupMenu->type(Fl_Menu_Button::POPUP3);

            p.mousePos = _getFocus();

            bool voiceMenu = false;
#ifdef MRV2_VOICE_OVER
            if (p.player)
            {
                const auto pos = _getRasterf();
                if (auto voice =
                        findVoiceOverAt(p.player, pos, _getButtonScale()))
                {
                    currentVoiceOver = voice;
                    p.popupMenu->add(
                        _("Voice Over/Delete"), 0,
                        (Fl_Callback*)voice_over_delete_cb, this);
                    p.popupMenu->add(
                        _("Audio/Clear"), 0, (Fl_Callback*)voice_over_clear_cb,
                        this);
                    p.popupMenu->add(
                        _("Audio/Append"), 0,
                        (Fl_Callback*)voice_over_append_cb, this);
                    voiceMenu = true;
                }
            }
#endif

            if (!voiceMenu)
                p.ui->uiMain->fill_menu(p.popupMenu);

            p.popupMenu->popup();

            delete p.popupMenu;
            p.popupMenu = nullptr;
            return 1;
        }

        int TimelineViewport::_handlePopupLinkMenu(
            [[maybe_unused]] int event) noexcept
        {
            TLRENDER_P();

            if (!p.player || p.actionMode != ActionMode::kLink)
                return 0;

            auto annotation = p.player->getAnnotation();
            if (!annotation)
                return 0;

            p.mousePos = _getFocus();
            auto link =
                findLinkShapeAt(annotation, _getRasterf(), _getButtonScale());
            if (!link)
                return 0;

#ifdef MRV2_LINK_SHAPE
            // Left click: the link handles it (open it, drag it, etc.).
            if (Fl::event_button1())
                return dynamic_cast<LinkShape*>(link.get())->handle(event);

            // Any other button: link context menu.
            currentLink = link;

            Fl_Group::current(0);
            p.popupMenu = new Fl_Menu_Button(0, 0, 0, 0);
            p.popupMenu->textsize(14);
            p.popupMenu->type(Fl_Menu_Button::POPUP3);
            p.popupMenu->add(
                _("Link/Open"), 0, (Fl_Callback*)link_open_cb, link.get());
            p.popupMenu->add(
                _("Link/Edit"), 0, (Fl_Callback*)link_edit_cb, link.get());
            p.popupMenu->add(
                _("Link/Delete"), 0, (Fl_Callback*)link_delete_cb, this);
            p.popupMenu->popup();

            delete p.popupMenu;
            p.popupMenu = nullptr;
            return 1;
#else
            return 0;
#endif
        }

        void TimelineViewport::_updateLinkTooltip()
        {
            TLRENDER_P();

            std::shared_ptr<tl::draw::Shape> link;
            if (p.player)
            {
                link = findLinkShapeAt(
                    p.player->getAnnotation(), _getRasterf(),
                    _getButtonScale());
            }

            if (!link)
            {
                _hideLinkTooltip();
                return;
            }

            int X = Fl::event_x_root();
            int Y = Fl::event_y_root();

#ifndef __EMSCRIPTEN__
            if (desktop::Wayland())
            {
                X -= p.ui->uiMain->x_root();
                Y -= p.ui->uiMain->y_root();
            }
#endif

            if (!p.tooltip)
            {
#ifndef __EMSCRIPTEN__
                if (desktop::Wayland())
                    Fl_Group::current(p.ui->uiMain);
                else
                    Fl_Group::current(0);
#else
                Fl_Group::current(p.ui->uiMain);
#endif
                p.tooltip = new Tooltip(X, Y, 160, 40);
            }

            p.tooltip->position(X, Y);
#ifndef __EMSCRIPTEN__
            p.tooltip->copy_label(linkLabel(link).c_str());
#endif
            if (!p.tooltip->shown() || !p.tooltip->visible())
                p.tooltip->show();
        }

        void TimelineViewport::_hideLinkTooltip()
        {
            if (_p->tooltip)
                _p->tooltip->hide();
        }

        // ---------------------------------------------------------------
        // Multiline text (Vulkan/WGPU only)
        // ---------------------------------------------------------------

#if defined(VULKAN_BACKEND) || defined(WEBGPU_BACKEND)
        //! Handle a click inside the multiline text widget or on its accept
        //! corner.  Returns true if the event was consumed (value in ret).
        bool TimelineViewport::_handleMultilineClick(int event, int& ret)
        {
            TLRENDER_P();

            if (!p.multilineText)
                return false;

            const math::Vector2i pos =
                multilinePos(_getRaster(), getRenderSize().h);
            if (isInAcceptCorner(p.multilineText->box, pos))
            {
                ret = acceptMultilineInput();
                return true;
            }

            if (math::contains(p.multilineText->box, pos))
            {
                p.multilineText->handle_mouse_click(event, pos);
                redrawWindows();
                ret = 1;
                return true;
            }
            return false;
        }

        //! Give the multiline text widget first go at every event.
        //! Returns true if the event was consumed (value in ret).
        bool TimelineViewport::_handleMultilineEvent(int event, int& ret)
        {
            TLRENDER_P();

            p.mousePos = _getFocus();
            const math::Vector2i pos =
                multilinePos(_getRaster(), getRenderSize().h);
            const auto& box = p.multilineText->box;

            switch (event)
            {
            case FL_ENTER:
            case FL_FOCUS:
                set_cursor(FL_CURSOR_CROSS);
                ret = 1;
                return true;
            case FL_LEAVE:
            case FL_UNFOCUS:
                set_cursor(FL_CURSOR_DEFAULT);
                ret = 1;
                return true;
            case Fl::Pen::HOVER:
            case FL_MOVE:
                if (isInAcceptCorner(box, pos))
                    set_cursor(FL_CURSOR_ARROW);
                else if (math::contains(box, pos))
                    set_cursor(FL_CURSOR_INSERT);
                else
                    set_cursor(FL_CURSOR_CROSS);
                ret = 1;
                return true;
            default:
                break;
            }

            // Handle a virtual FL_PASTE event that will get sent to the
            // multilineText widget.
            if (event == FL_KEYBOARD && Fl::event_ctrl() &&
                eventKey() == 'v')
            {
                Fl::paste(*this, 1);
                ret = 1;
                return true;
            }

            if (event == FL_PUSH && Fl::event_button2() &&
                math::contains(box, pos))
            {
                Fl::paste(*this, 0);
                ret = 1;
                return true;
            }

            // Outside of the text box the pen size hotkeys change the font
            // size.  This only applies to key presses.
            if (event == FL_KEYBOARD && !math::contains(box, pos))
            {
                const unsigned rawkey = eventKey();

                auto settings = App::app->settings();
                int fontSize = settings->getValue<int>(kFontSize);

                bool gotKey = true;
                if (kPenSizeMore.match(rawkey))
                    ++fontSize;
                else if (kPenSizeLess.match(rawkey))
                    --fontSize;
                else
                    gotKey = false;

                if (gotKey)
                {
                    const auto& renderSize = getRenderSize();
                    const float pct = std::max(1.F, renderSize.h / 1024.F);

                    fontSize = std::clamp(fontSize, 8, 120);
                    settings->setValue(kFontSize, fontSize);

                    p.multilineText->fontSize =
                        fontSize * pct * pixels_per_unit();
                    if (panel::annotationsPanel)
                        panel::annotationsPanel->refresh();
                    redrawWindows();
                    ret = 1;
                    return true;
                }
            }

            ret = p.multilineText->handle(event);
            if (ret)
            {
                redrawWindows();
                return true;
            }
            return false;
        }
#endif

        // ---------------------------------------------------------------
        // Pen / tablet events
        // ---------------------------------------------------------------

        int TimelineViewport::_handlePenTouch()
        {
            TLRENDER_P();

            p.mousePos = _getFocus();
            if (_handlePenViewGesture())
                return 1;

#if FLTK_HAVE_PEN_SUPPORT
            // A pen button (or Ctrl) acts like a right click.
            if (Fl::event_state(FL_CTRL) ||
                Fl::Pen::event_state(Fl::Pen::State::BUTTON0))
                return _popupRMBMenu();

            // Pen tip or eraser just touched the surface.  The eraser is only
            // honored once we have seen a real pen tip on this device.
            p.pressure = Fl::Pen::event_pressure();
            App* app = App::app;
            auto settings = app->settings();
            bool tablet = settings->getValue<bool>(kTabletPressure);
            if (!tablet) p.pressure = 1.F;
            const bool eraserTip =
                Fl::Pen::event_state(Fl::Pen::State::ERASER_DOWN);
            if (Fl::Pen::event_state(Fl::Pen::State::TIP_DOWN))
                p.sawPenTip = true;
            p.eraserActive = eraserTip && p.sawPenTip;
#else
            p.pressure = 1.F;
            p.eraserActive = false;
#endif

            p.mousePos = _getFocus();
            p.mousePress = p.mousePos;

            if (!children() && Fl::focus() != this)
                take_focus();

#if defined(VULKAN_BACKEND) || defined(WEBGPU_BACKEND)
            if (p.multilineText)
            {
                int ret = 0;
                if (_handleMultilineClick(Fl::Pen::TOUCH, ret))
                    return ret;
            }
#endif

            const int ret = _handlePushLeftMouseButton();
            _updatePixelBar();
            return ret;
        }

        int TimelineViewport::_handlePenDraw()
        {
            TLRENDER_P();

            const math::Vector2i oldPos = p.mousePos;
            p.mousePos = _getFocus();

            if (const int ret = _handlePenViewGesture())
            {
                _updatePixelBar();
                return ret;
            }

            const float oldPressure = p.pressure;
#if FLTK_HAVE_PEN_SUPPORT
            float pressure = Fl::Pen::event_pressure();
            App* app = App::app;
            auto settings = app->settings();
            bool tablet = settings->getValue<bool>(kTabletPressure);
            if (!tablet) pressure = 1.F;
            if (pressure <= 0.F)
                return 1;
            p.pressure = pressure;
#else
            p.pressure = 1.F;
#endif

            // On tiny movements keep the previous pressure if it was higher,
            // so the stroke width does not flicker.
            const int length2 = math::length2(p.mousePos - oldPos);
            const float width = _getPenSize();
            if (length2 < width && p.pressure < oldPressure)
                p.pressure = oldPressure;

            _handleDragLeftMouseButton();
            _updatePixelBar();
            return 1;
        }

        // ---------------------------------------------------------------
        // Mouse events
        // ---------------------------------------------------------------

        int TimelineViewport::_handleMouseEnter(const bool pen)
        {
            TLRENDER_P();

            p.lastEvent = 0;

            if (pen)
            {
                p.lastCursor = FL_CURSOR_NONE;
            }
            else
            {
                // We have children if we are editing a text widget, so we do
                // not grab focus in that case.
                if (!children())
                {
                    Fl_Widget* oldFocus = Fl::focus();
                    if (p.ui->uiPrefs->RaiseOnEnter->value())
                        Fl::focus(this);
                    if (oldFocus)
                        oldFocus->redraw();
                }

#ifdef __APPLE__
                if (p.ui->uiMenuBar && p.ui->uiPrefs->MacOSMenus->value())
                    p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
#endif
            }

            _updateCursor();
            _updatePixelBar();
            updateCoords();
            redraw();
            return 1;
        }

        int TimelineViewport::_handleMouseLeave()
        {
            TLRENDER_P();

            p.lastEvent = 0;
            p.lastCursor = FL_CURSOR_NONE;

            _hideLinkTooltip();

            const float NaN = std::numeric_limits<float>::quiet_NaN();
            image::Color4f rgba(NaN, NaN, NaN, NaN);
            _updatePixelBar(rgba);

            set_cursor(FL_CURSOR_DEFAULT);

            redraw(); // to clear the drawing cursor
            return 1;
        }

        int TimelineViewport::_handleMousePush()
        {
            TLRENDER_P();

            p.eraserActive = false;

            p.mousePos = _getFocus();

#if defined(VULKAN_BACKEND) || defined(WEBGPU_BACKEND)
            if (p.multilineText)
            {
                int ret = 0;
                if (_handleMultilineClick(FL_PUSH, ret))
                    return ret;
            }
#endif

            if (const int ret = _handlePopupLinkMenu(FL_PUSH))
                return ret;

            p.mousePress = p.mousePos;
            if (!children() && Fl::focus() != this && Fl::event_button1())
                take_focus();

            if (Fl::event_button1())
            {
                if (Fl::event_ctrl())
                {
                    // Ctrl + left button pans like the middle button.  Store
                    // the playback mode here, as the release will restore it.
                    _storePlaybackMode();
                    p.viewPosMousePress = p.viewPos;
                    return 1;
                }

                return _handlePushLeftMouseButton();
            }

            if (Fl::event_button2())
            {
                p.viewPosMousePress = p.viewPos;
                if (p.actionMode == ActionMode::kRotate)
                    p.lastEvent = FL_PUSH;
                return 1;
            }

            if (Fl::event_button3())
            {
                if (Fl::event_alt())
                {
                    // Alt + right button drag zooms.
                    p.last_x = p.event_x;
                    return 1;
                }

                p.presentationTime = std::chrono::high_resolution_clock::now();

                set_cursor(FL_CURSOR_DEFAULT);
                _popupRMBMenu();
                _updateCursor();
            }
            return 1;
        }

        int TimelineViewport::_handleMouseMove()
        {
            TLRENDER_P();

            p.mousePos = _getFocus();

            if (_handlePenViewGesture())
            {
                _updatePixelBar();
                updateCoords();
                return 1;
            }

#ifndef OPENGL_BACKEND
            p.lastCursor = FL_CURSOR_NONE;
            _updateCursor();
#endif

            updateCoords();

            // If we are drawing or erasing, draw the graphic cursor.
            if (hasDrawnCursor(p.actionMode))
            {
                if (currentVoiceOver)
                    currentMouseData.pos = _getRasterf();

                redrawWindows();
            }

            if (p.actionMode == ActionMode::kLink)
                _updateLinkTooltip();
            else
                _hideLinkTooltip();

            if (p.presentation)
                p.presentationTime = std::chrono::high_resolution_clock::now();

            _updatePixelBar();
            return 1;
        }

        int TimelineViewport::_handleMouseDrag()
        {
            TLRENDER_P();

            p.mousePos = _getFocus();

            if (Fl::event_button1())
            {
#if defined(VULKAN_BACKEND) || defined(WEBGPU_BACKEND)
                if (p.multilineText)
                {
                    const math::Vector2i pos =
                        multilinePos(_getRaster(), getRenderSize().h);
                    if (math::contains(p.multilineText->box, pos))
                    {
                        const int ret =
                            p.multilineText->handle_mouse_click(FL_DRAG, pos);
                        if (ret)
                        {
                            redrawWindows();
                            return ret;
                        }
                    }
                }
#endif

                // Ctrl + left button pans like the middle button.
                if (Fl::event_ctrl())
                    return _handleDragMiddleMouseButton();

                const int ret = _handleDragLeftMouseButton();
                _updatePixelBar();
                return ret;
            }

            if (Fl::event_button2())
                return _handleDragMiddleMouseButton();

            if (Fl::event_button3() && Fl::event_alt())
            {
                // Alt + right button drag zooms.
                const float speed = _getZoomSpeedValue() / 4.0F / kZoomDragStep;

                const int dx = p.last_x - p.event_x;
                if (std::abs(dx) < kZoomDragStep)
                    return 1;

                p.last_x = p.event_x;

                const float zoom = clampZoom(viewZoom() * zoomFactor(dx, speed));
                setViewZoom(zoom, p.mousePress);
            }

            updateCoords();
            redrawWindows();
            return 1;
        }

        void TimelineViewport::_handleReleaseScrub(const bool pen)
        {
            TLRENDER_P();

            p.rotDir.x = p.rotDir.y = 0;

            // A pen lift has no mouse button, treat it as the left one.
            if (!pen && Fl::event_button() != FL_LEFT_MOUSE)
                return;

            if (p.lastEvent == FL_DRAG)
            {
                p.lastEvent = 0;

                // A Shift + drag is a selection and does not touch playback,
                // unless a scrub was already in progress.
                if (p.isScrubbing || !Fl::event_shift())
                {
                    p.isScrubbing = false;
                    if (!p.player)
                        return;
                    p.player->setPlayback(p.playbackMode);

                    panel::redrawThumbnails();
                }
            }
            else if (
                p.lastEvent == FL_PUSH && p.actionMode == ActionMode::kScrub)
            {
                // A click without dragging.
                p.lastEvent = 0;
                if (p.ui->uiPrefs->SingleClickPlayback->value())
                {
                    togglePlayback();
                }
                else
                {
                    p.isScrubbing = false;
                    if (p.player)
                        p.player->setPlayback(p.playbackMode);
                    panel::redrawThumbnails();
                }
            }
        }

        namespace
        {
            //! True if both shapes have the same geometry (points, or
            //! center and radii).  Unknown shape types count as different.
            bool sameGeometry(const std::shared_ptr<draw::Shape>& a,
                              const std::shared_ptr<draw::Shape>& b)
            {
                if (!a || !b)
                    return false;

                const auto pa = std::dynamic_pointer_cast<draw::PathShape>(a);
                const auto pb = std::dynamic_pointer_cast<draw::PathShape>(b);
                if (pa && pb)
                {
                    if (pa->pts.size() != pb->pts.size())
                        return false;
                    for (size_t i = 0; i < pa->pts.size(); ++i)
                    {
                        if (pa->pts[i].x != pb->pts[i].x ||
                            pa->pts[i].y != pb->pts[i].y)
                            return false;
                    }
                    return true;
                }

#ifdef VULKAN_BACKEND
                const auto ca = std::dynamic_pointer_cast<VKCircleShape>(a);
                const auto cb = std::dynamic_pointer_cast<VKCircleShape>(b);
                if (ca && cb)
                    return ca->center == cb->center &&
                           ca->radius == cb->radius &&
                           ca->radiusY == cb->radiusY;
#endif
#ifdef OPENGL_BACKEND
                const auto ca = std::dynamic_pointer_cast<GLCircleShape>(a);
                const auto cb = std::dynamic_pointer_cast<GLCircleShape>(b);
                if (ca && cb)
                    return ca->center == cb->center &&
                           ca->radius == cb->radius;
#endif
#ifdef WEBGPU_BACKEND
                const auto ca = std::dynamic_pointer_cast<WGPUCircleShape>(a);
                const auto cb = std::dynamic_pointer_cast<WGPUCircleShape>(b);
                if (ca && cb)
                    return ca->center == cb->center &&
                           ca->radius == cb->radius;
#endif
                return false;
            }
        } // namespace

        int TimelineViewport::_handleReleaseManipulator()
        {
            TLRENDER_P();

            p.lastEvent = 0;

            auto player = getTimelinePlayer();
            if (!player)
                return 0;

            auto annotation = player->getAnnotation();
            if (!annotation)
                return 0;

            if (!p.selectedShape || !p.beforeShape)
                return 0;

            // A click that only selected the shape (no move or resize) has
            // nothing to undo.  Recording it would leave a do-nothing step in
            // the undo history, e.g. between a deletion and its undo.
            if (sameGeometry(p.selectedShape, p.beforeShape))
                return 1;

            player->commitShapeEdit(annotation, p.selectedShape,
                                    p.beforeShape);

            return 1;
        }

        int TimelineViewport::_handleReleaseDrawing()
        {
            TLRENDER_P();

            p.lastEvent = 0;

            auto player = getTimelinePlayer();
            if (!player)
                return 0;

            auto annotation = player->getAnnotation();
            if (!annotation)
                return 0;

            std::shared_ptr<draw::Shape> shape = annotation->lastShape();

            if (_handleReleaseLeftMouseButtonShapes())
                return 1;

            if (!shape || !shape->laser)
                return 1;

            // Laser pointer: fade the stroke away.
#ifdef MRV2_NETWORK
            tcp->pushMessage("Laser Fade", 0);
#endif
            LaserFadeData* laserData = new LaserFadeData;
            laserData->view = reinterpret_cast<MyViewport*>(this);
            laserData->annotation = annotation;
            laserData->shape = shape;

            Fl::add_timeout(
                kLaserFadeTimeout, (Fl_Timeout_Handler)laserFade_cb, laserData);
            return 1;
        }

        int TimelineViewport::_handleMouseRelease(const bool pen)
        {
            TLRENDER_P();

            p.lastCursor = FL_CURSOR_NONE;
            _updateCursor();
            p.eraserActive = false;

            switch (p.actionMode)
            {
            case ActionMode::kManipulator:
                return _handleReleaseManipulator();
                return 1;
            case ActionMode::kPolygon:
            case ActionMode::kFilledPolygon:
                return 1;
            case ActionMode::kScrub:
            case ActionMode::kRotate:
                _handleReleaseScrub(pen);
                break;
            case ActionMode::kDraw:
            case ActionMode::kArrow:
            case ActionMode::kRectangle:
            case ActionMode::kCircle:
            case ActionMode::kErase:
                return _handleReleaseDrawing();
            case ActionMode::kVoice:
                currentMouseData.pressed = false;
                break;
            default:
                break;
            }

            p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
            return 1;
        }

        int TimelineViewport::_handleMouseWheel()
        {
            TLRENDER_P();

            if (Fl::belowmouse() != this)
                return 0;

            const float dy = Fl::event_dy();

            if (_isEnvironmentMap())
            {
                auto o = p.environmentMapOptions;
                o.focalLength += dy;
                setEnvironmentMapOptions(o);
                redrawWindows();
                return 1;
            }

            if (Fl::event_ctrl())
            {
                if (p.player)
                    _scrub(-dy);
                return 1;
            }

            const float zoom =
                clampZoom(viewZoom() * zoomFactor(dy, _getZoomSpeedValue()));
            setViewZoom(zoom, _getFocus());
            return 1;
        }

        // ---------------------------------------------------------------
        // Keyboard
        // ---------------------------------------------------------------

        //! Escape / Enter while recording or playing a voice over.
        bool TimelineViewport::_handleVoiceOverKey(
            [[maybe_unused]] const unsigned rawkey)
        {
#ifdef MRV2_VOICE_OVER
            if (!currentVoiceOver)
                return false;

            const bool escape = rawkey == FL_Escape;
            const bool enter = rawkey == FL_Enter;
            if (!escape && !enter)
                return false;

            switch (currentVoiceOver->getStatus())
            {
            case voice::RecordStatus::Recording:
                if (enter)
                {
                    _stopVoiceRecording(currentVoiceOver);
                    return true;
                }

                switch (fl_choice(
                    _("Really cancel voice over recording?"), _("Cancel"),
                    _("Record Again"), _("Delete"), nullptr))
                {
                case 0: // Cancel
                    _stopVoiceRecording(currentVoiceOver);
                    break;
                case 1: // Record again
                    _startVoiceRecording(currentVoiceOver);
                    break;
                case 2: // Delete
                default:
                    currentVoiceOver->stopRecording();
                    voiceOverDelete();
                    break;
                }
                return true;
            case voice::RecordStatus::Playing:
                _stopVoicePlaying(currentVoiceOver);
                return true;
            default:
                return false;
            }
#else
            return false;
#endif
        }

        //! Handle a key press.  fallback is returned if no hotkey matched and
        //! the menus did not take the key either.
        int TimelineViewport::_handleKeyboard(const int fallback)
        {
            TLRENDER_P();

            const unsigned rawkey = eventKey();

            if (_handleVoiceOverKey(rawkey))
                return 1;

            // Delete the selected shape (undoable).  Text being edited has
            // the keyboard focus in a child widget, so it never gets here.
            if (rawkey == FL_Delete && p.selectedShape && p.player)
            {
                auto annotation = p.player->getAnnotation();

                // Index of the shape, needed by the remote machines.  It has
                // to be found before the shape is removed.
                int index = -1;
                if (annotation)
                {
                    const auto& shapes = annotation->shapes;
                    const auto it = std::find(
                        shapes.begin(), shapes.end(), p.selectedShape);
                    if (it != shapes.end())
                        index = static_cast<int>(it - shapes.begin());
                }

                if (annotation &&
                    p.player->removeShape(annotation, p.selectedShape))
                {
#ifdef MRV2_NETWORK
                    if (index >= 0 && p.ui->uiPrefs->SendAnnotations->value())
                        tcp->pushMessage("Delete Shape", index);
#endif
                    if (currentLink == p.selectedShape)
                        currentLink.reset();
                    p.selectedShape.reset();
                    p.beforeShape.reset();

                    p.ui->uiTimeline->redraw();
                    redrawWindows();
                    updateUndoRedoButtons();
                    return 1;
                }
            }

            // Display options.
            if (kResetChanges.match(rawkey))
            {
                p.ui->uiGamma->value(1.0);
                p.ui->uiGain->value(1.0);
                p.ui->uiSaturation->value(1.0);
                p.ui->uiGammaInput->value(1.0);
                p.ui->uiGainInput->value(1.0);
                p.ui->uiSaturationInput->value(1.0);
                updateDisplayOptions();
                _refresh();
                return 1;
            }
            if (kExposureMore.match(rawkey))
            {
                p.ui->uiExposureMore->do_callback();
                return 1;
            }
            if (kExposureLess.match(rawkey))
            {
                p.ui->uiExposureLess->do_callback();
                return 1;
            }
            if (kGammaMore.match(rawkey))
            {
                stepValue(p.ui->uiGamma, kColorStep);
                return 1;
            }
            if (kGammaLess.match(rawkey))
            {
                stepValue(p.ui->uiGamma, -kColorStep, 0.1F);
                return 1;
            }
            if (kSaturationLess.match(rawkey))
            {
                stepValue(p.ui->uiSaturation, -kColorStep, 0.F);
                return 1;
            }
            if (kSaturationMore.match(rawkey))
            {
                stepValue(p.ui->uiSaturation, kColorStep);
                return 1;
            }

            // Window and UI.
            if (kToggleEditMode.match(rawkey))
            {
                p.ui->uiEdit->do_callback();
                return 1;
            }
            if (kToggleToolBar.match(rawkey))
            {
                toggle_action_tool_bar(nullptr, p.ui);
                save_ui_state(p.ui, p.ui->uiToolsGroup);
                return 1;
            }
            if (kShapeFrameStepFwd.match(rawkey))
            {
                next_annotation_cb(nullptr, p.ui);
                return 1;
            }
            if (kShapeFrameStepBack.match(rawkey))
            {
                previous_annotation_cb(nullptr, p.ui);
                return 1;
            }
            if (kFitScreen.match(rawkey))
            {
                frameView();
                return 1;
            }
            if (kResizeMainWindow.match(rawkey))
            {
                resizeWindow();
                return 1;
            }
            if (kCenterImage.match(rawkey))
            {
                centerView();
                return 1;
            }

            // Action modes.
            const auto switchMode = [&](auto& hotkey, const ActionMode mode)
            {
                if (!hotkey.match(rawkey))
                    return false;
                setActionMode(mode);
                return true;
            };

            if (switchMode(kTextMode, ActionMode::kText))
                return 1;

            if (kScrubMode.match(rawkey))
            {
                // Set actionMode to selection to make sure it is cleared in
                // case it was active.
                p.actionMode = ActionMode::kSelection;
                setActionMode(ActionMode::kScrub);
                return 1;
            }

            if (switchMode(kManipulatorMode, ActionMode::kManipulator) ||
                switchMode(kDrawMode, ActionMode::kDraw) ||
                switchMode(kEraseMode, ActionMode::kErase) ||
                switchMode(kPolygonMode, ActionMode::kPolygon) ||
                switchMode(kArrowMode, ActionMode::kArrow) ||
                switchMode(kCircleMode, ActionMode::kCircle) ||
                switchMode(kRectangleMode, ActionMode::kRectangle) ||
                switchMode(kVoiceMode, ActionMode::kVoice) ||
                switchMode(kLinkMode, ActionMode::kLink))
                return 1;

            if (usesPenSize(p.actionMode))
            {
                if (kPenSizeMore.match(rawkey))
                {
                    changePenSize(+1);
                    redrawWindows();
                    return 1;
                }
                if (kPenSizeLess.match(rawkey))
                {
                    changePenSize(-1);
                    redrawWindows();
                    return 1;
                }
            }

            if (switchMode(kAreaMode, ActionMode::kSelection))
                return 1;

            // Playback.
            if (kPlayDirection.match(rawkey))
            {
                togglePlayback();
                return 1;
            }
            if (kPlayFwd.match(rawkey))
            {
                playForwards();
                return 1;
            }
            if (kPlayBack.match(rawkey))
            {
                playBackwards();
                return 1;
            }
            if (kFrameStepFwd.match(rawkey))
            {
                frameNext();
                return 1;
            }
            if (kFrameStepBack.match(rawkey))
            {
                framePrev();
                return 1;
            }
            if (kRedoDraw.match(rawkey))
            {
                redo();
                return 1;
            }
            if (kUndoDraw.match(rawkey))
            {
                undo();
                return 1;
            }
            if (kToggleMuteAudio.match(rawkey))
            {
#ifdef __EMSCRIPTEN__
                auto c = p.ui;
#else
                TimelineClass* c = p.ui->uiTimeWindow;
#endif
                c->uiAudioTracks->value(!c->uiAudioTracks->value());
                c->uiAudioTracks->do_callback();
                return 1;
            }

            // Zoom.
            if (kZoomIn.match(rawkey))
            {
                setViewZoom(viewZoom() * 2, _getFocus());
                return 1;
            }
            if (kZoomOut.match(rawkey))
            {
                setViewZoom(viewZoom() * 0.5, _getFocus());
                return 1;
            }

            // Pen color, channels and files.
            if (kSwitchPenColor.match(rawkey))
            {
                flip_pen_color_cb(nullptr, p.ui);
                return 1;
            }
            if (kPreviousChannel.match(rawkey))
            {
                previous_channel_cb(nullptr, p.ui);
                return 1;
            }
            if (kNextChannel.match(rawkey))
            {
                next_channel_cb(nullptr, p.ui);
                return 1;
            }
            if (kPreviousImage.match(rawkey))
            {
                previous_file_cb(nullptr, p.ui);
                return 1;
            }
            if (kNextImage.match(rawkey))
            {
                next_file_cb(nullptr, p.ui);
                return 1;
            }
            if (kPreviousImageLimited.match(rawkey))
            {
                previous_file_limited_cb(nullptr, p.ui);
                return 1;
            }
            if (kNextImageLimited.match(rawkey))
            {
                next_file_limited_cb(nullptr, p.ui);
                return 1;
            }

            // Zoom to a fixed value with the number keys.
            if (!Fl::event_state(FL_SHIFT) && !Fl::event_state(FL_ALT) &&
                !Fl::event_state(FL_META) && rawkey >= kZoomMin.key &&
                rawkey <= kZoomMax.key)
            {
                if (rawkey == kZoomMin.key)
                {
                    viewZoom1To1();
                }
                else
                {
                    float z = (float)(rawkey - kZoomMin.key);
                    if (Fl::event_state(FL_CTRL))
                        z = 1.0F / z;
                    setViewZoom(z, _getFocus());
                }
                return 1;
            }

            // Let the menus have a go at it when the menu bar is hidden or
            // this is the secondary viewport.
            bool primary = true;
            if (p.ui->uiSecondary &&
                p.ui->uiSecondary->viewport() ==
                    reinterpret_cast<MyViewport*>(this))
                primary = false;

            int ret = fallback;
            if (!p.ui->uiMenuGroup->visible() || !primary)
                ret = p.ui->uiMenuBar->handle(FL_SHORTCUT);

#ifdef _WIN32
            // Swallow Left Alt key presses, as Windows tries to focus on the
            // menus.
            if (rawkey == FL_Alt_L)
                return 1;
#endif

            return ret;
        }

        // ---------------------------------------------------------------
        // Main event dispatcher
        // ---------------------------------------------------------------

        int TimelineViewport::handle(int event)
        {
            TLRENDER_P();

#ifdef DEBUG_EVENTS
            if (event != FL_MOVE && event != FL_NO_EVENT)
            {
                LOG_STATUS("EVENT=" << fl_eventnames[event]);
                LOG_INFO("FOCUS=" << Fl::focus());
                LOG_INFO("BELOWMOUSE? " << (Fl::belowmouse() == this));
            }
#endif

            int ret = BACKEND_SUPER_CLASS::handle(event);

            // Track Alt ourselves, see sAltKeyDown.
            if (event == FL_KEYBOARD || event == FL_KEYUP)
            {
                const int key = Fl::event_key();
                if (key == FL_Alt_L || key == FL_Alt_R)
                    sAltKeyDown = (event == FL_KEYBOARD);
            }
            else if (event == FL_UNFOCUS)
            {
                sAltKeyDown = false;
            }

            // Keys, and clicks already taken by a child, only matter to us
            // when we own the keyboard focus.  (FL_KEYDOWN == FL_KEYBOARD.)
            if ((event == FL_KEYBOARD || event == FL_KEYUP ||
                 (event == FL_PUSH && ret == 1)) &&
                Fl::focus() != this)
            {
                return ret;
            }

            p.event_x = Fl::event_x();
            p.event_y = Fl::event_y();

#if defined(VULKAN_BACKEND) || defined(WEBGPU_BACKEND)
            // The base class result is ignored on Vulkan.
            ret = 0;
            if (p.multilineText && _handleMultilineEvent(event, ret))
                return ret;
#endif

            switch (event)
            {
            case FL_FOCUS:
                return 1;
            case Fl::Pen::ENTER:
                return _handleMouseEnter(true);
            case FL_ENTER:
                return _handleMouseEnter(false);
            case FL_UNFOCUS:
            case Fl::Pen::LEAVE:
            case FL_LEAVE:
                return _handleMouseLeave();
            case Fl::Pen::TOUCH:
                return _handlePenTouch();
            case Fl::Pen::DRAW:
                return _handlePenDraw();
            case FL_PUSH:
                return _handleMousePush();
            case Fl::Pen::HOVER:
            case FL_MOVE:
                return _handleMouseMove();
            case Fl::Pen::BUTTON_PUSH:
                return _handlePenButton(true);
            case Fl::Pen::BUTTON_RELEASE:
                return _handlePenButton(false);
            case Fl::Pen::LIFT:
                return _handleMouseRelease(true);
            case FL_RELEASE:
                return _handleMouseRelease(false);
            case FL_DRAG:
                return _handleMouseDrag();
            case FL_MOUSEWHEEL:
                return _handleMouseWheel();
            case FL_KEYBOARD:
                return _handleKeyboard(ret);
            case FL_DND_ENTER:
            case FL_DND_LEAVE:
            case FL_DND_DRAG:
            case FL_DND_RELEASE:
                return 1;
            case FL_PASTE:
            {
                std::string text;
                if (Fl::event_text())
                    text = Fl::event_text();
                dragAndDrop(text);
                return 1;
            }
            default:
                break;
            }

            return ret;
        }

        // ---------------------------------------------------------------
        // Drag and drop
        // ---------------------------------------------------------------

        void TimelineViewport::dragAndDrop(const std::string& text) noexcept
        {
            TLRENDER_P();

            std::vector<std::string> loadFiles;
            auto tmpFiles = string::split(text, '\n');

            for (auto file : tmpFiles)
            {
                if (!file::isNetwork(file))
                {
                    const size_t pos = file.find("://");
                    if (pos != std::string::npos)
                        file = file.substr(pos + 3, file.size());

                    if (file.empty())
                        continue;

#ifdef __linux__
                    // Nautilus returns files with spaces in html ( %20% )
                    // format.
                    char* decode = strdup(file.c_str());
                    fl_decode_uri(decode);
                    file = decode;
                    free(decode);
#endif
                }

                if (file::isDirectory(file))
                {
                    std::vector<std::string> movies, sequences, audios;
                    parse_directory(file, movies, sequences, audios);
                    loadFiles.insert(
                        loadFiles.end(), movies.begin(), movies.end());
                    loadFiles.insert(
                        loadFiles.end(), sequences.begin(), sequences.end());
                    loadFiles.insert(
                        loadFiles.end(), audios.begin(), audios.end());
                    continue;
                }

                // Google Chrome will shorten out URLs when they are https.
                const file::Path path(file);
                if (!file::isReadable(file) && file::isValidType(path))
                    file = "https://" + file;

                loadFiles.push_back(file);
            }

            open_files_cb(loadFiles, p.ui);
        }

    } // namespace BACKEND_NAMESPACE

} // namespace mrv
