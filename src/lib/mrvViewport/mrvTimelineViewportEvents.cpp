// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

// #define DEBUG_EVENTS 1

#include "mrvWidgets/mrViewer.h"

#include "mrvViewport/mrvTimelineViewport.h"

#include "mrvApp/mrvSettingsObject.h"

#ifdef VULKAN_BACKEND
#    include "mrvVk/mrvVkShape.h"
#endif

#ifdef OPENGL_BACKEND
#    include "mrvGL/mrvGLShape.h"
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
#include <FL/names.h>
#endif

#include <memory>
#include <cmath>
#include <algorithm>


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

    const char* kModule = "view";

} // namespace

namespace mrv
{

    namespace
    {
        inline int signbit(int num)
        {
            int sign = 0;
            if (num > 0)
                sign = 1;
            else if (num < 0)
                sign = -1;
            return sign;
        }

        bool isDrawAction(ActionMode mode)
        {
            switch(mode)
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

    } // namespace


    namespace BACKEND_NAMESPACE
    {
        namespace
        {
            void link_open_cb(Fl_Menu_*, tl::draw::Shape* shape)
            {
#ifdef VULKAN_BACKEND
                VKLinkShape* s;
                if (!(s = dynamic_cast<VKLinkShape*>(shape)))
                    return;
                s->open();
#endif
#ifdef OPENGL_BACKEND
                GLLinkShape* s;
                if (!(s = dynamic_cast<GLLinkShape*>(shape)))
                    return;
                s->open();
#endif
#ifdef WEBGPU_BACKEND
#endif
            }

            void link_edit_cb(Fl_Menu_*, tl::draw::Shape* shape)
            {
#ifdef VULKAN_BACKEND
                VKLinkShape* s;
                if (!(s = dynamic_cast<VKLinkShape*>(shape)))
                    return;
                s->edit();
#endif
#ifdef OPENGL_BACKEND
                GLLinkShape* s;
                if (!(s = dynamic_cast<GLLinkShape*>(shape)))
                    return;
                s->edit();
#endif
#ifdef WEBGPU_BACKEND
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
        }

        void TimelineViewport::linkDelete()
        {
            TLRENDER_P();

            if (!currentLink)
                return;

            if (!p.player)
                return;

            auto annotation = p.player->getAnnotation();
            if (!annotation)
                return;

            annotation->shapes.erase(
                std::remove_if(annotation->shapes.begin(),
                               annotation->shapes.end(),
                               [this](const std::shared_ptr<tl::draw::Shape>& a){
                                   return a == currentLink;
                               }),
                annotation->shapes.end()
                );

            currentLink.reset();

            if (annotation->shapes.empty())
                p.player->removeAnnotation(annotation);

            redrawWindows();
        }

        void TimelineViewport::voiceOverDelete()
        {
            TLRENDER_P();

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
            if (!currentVoiceOver)
                return;

            if (!p.player)
                return;

            auto annotation = p.player->getVoiceAnnotation();
            if (!annotation)
                return;

            annotation->voices.erase(
                std::remove_if(annotation->voices.begin(),
                               annotation->voices.end(),
                               [this](const std::shared_ptr<voice::VoiceOver>& a){
                                   return a == currentVoiceOver;
                               }),
                annotation->voices.end()
                );

            currentVoiceOver.reset();

            if (annotation->voices.empty())
                p.player->removeAnnotation(annotation);

            redrawWindows();
#endif
        }

        void TimelineViewport::voiceOverClear()
        {
#ifdef TLRENDER_FFMPEG
            if (!currentVoiceOver)
                return;

            currentVoiceOver->clear();
            redrawWindows();
#endif
        }

        void TimelineViewport::voiceOverAppend()
        {
#ifdef TLRENDER_FFMPEG
            if (!currentVoiceOver)
                return;

            currentVoiceOver->appendRecording();
            redrawWindows();

            Fl::add_timeout(kVoiceTimeout,
                            (Fl_Timeout_Handler)record_mouse_position_cb, this);
#endif
        }

        void TimelineViewport::recordMousePosition()
        {
#ifdef TLRENDER_FFMPEG
            if (!currentVoiceOver)
                return;

            currentVoiceOver->appendMouseData(currentMouseData);
            redrawWindows();

            if (currentVoiceOver->getStatus() == voice::RecordStatus::Recording)
            {
                Fl::repeat_timeout(kVoiceTimeout,
                                   (Fl_Timeout_Handler)record_mouse_position_cb, this);
            }
#endif
        }

        void TimelineViewport::playMousePosition()
        {
#ifdef TLRENDER_FFMPEG
            if (!currentVoiceOver)
                return;

            currentVoiceOver->tick();
            redrawWindows();

            if (currentVoiceOver->getStatus() == voice::RecordStatus::Playing)
            {
                Fl::repeat_timeout(kVoiceTimeout,
                                   (Fl_Timeout_Handler)play_mouse_position_cb,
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

        //! This callback must be part of TimelineViewport as CommandInterpreter will call it.
        void TimelineViewport::laserFade_cb(LaserFadeData* data)
        {
            MyViewport* view = data->view;
            view->laserFade(data);
        }

        void TimelineViewport::laserFade(LaserFadeData* data)
        {
            auto s = data->shape;
            s->fade -= kLaserFade;
            if (s->fade <= 0.F)
            {
                Fl::remove_timeout((Fl_Timeout_Handler)laserFade_cb, data);
                // Remove shape from list
                data->annotation->remove(s);
                if (data->annotation->empty())
                {
                    auto player = getTimelinePlayer();
                    if (!player)
                        return;
                    player->removeAnnotation(data->annotation);
                    updateUndoRedoButtons();
                }
                // Remove callback data
                delete data;
            }
            else
            {
                Fl::repeat_timeout(
                    kLaserFadeTimeout, (Fl_Timeout_Handler)laserFade_cb, data);
            }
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

        int TimelineViewport::_handleCompareOverlay() noexcept
        {
            TLRENDER_P();

            int ret = 0;
            if (Fl::event_alt())
            {
                float dx = p.event_x / (float)w();
                p.compareOptions.overlay = dx;
                App::app->filesModel()->setCompareOptions(p.compareOptions);
                return 1;
            }
            return ret;
        }

        int TimelineViewport::_handleCompareWipe() noexcept
        {
            TLRENDER_P();

            int ret = 0;
            if (Fl::event_alt())
            {
                math::Vector2f pos = _getRasterf();
                const auto& renderSize = getRenderSize();

                float dx = pos.x / renderSize.w;
                float dy = pos.y / renderSize.h;

                p.compareOptions.wipeCenter.x = dx;
                p.compareOptions.wipeCenter.y = 1.0F - dy;
                App::app->filesModel()->setCompareOptions(p.compareOptions);
                redrawWindows();
                ret = 1;
            }
            else if (Fl::event_shift())
            {
                float dx = p.event_x / (float)w() * 360.F;
                p.compareOptions.wipeRotation = dx;
                App::app->filesModel()->setCompareOptions(p.compareOptions);
                redrawWindows();
                ret = 1;
            }
            return ret;
        }

        int TimelineViewport::_handleDragLeftMouseButton() noexcept
        {
            TLRENDER_P();

            int ret = 0;
            if (p.compareOptions.mode == timeline::CompareMode::Wipe)
            {
                ret = _handleCompareWipe();
            }
            else if (p.compareOptions.mode == timeline::CompareMode::Overlay)
            {
                ret = _handleCompareOverlay();
            }

            if (ret == 0)
            {
                if (p.actionMode == ActionMode::kScrub ||
                    (p.actionMode == ActionMode::kRotate && _isEnvironmentMap()))
                {
                    p.lastEvent = FL_DRAG;

                    const auto& pos = _getFocus();
                    int dx = pos.x - p.mousePress.x;

                    if (Fl::event_shift() && _isEnvironmentMap())
                    {
                        const float speed = _getZoomSpeedValue();
                        auto o = p.environmentMapOptions;
                        o.focalLength += dx * speed;
                        p.mousePress = pos;
                        setEnvironmentMapOptions(o);
                    }
                    else
                    {
                        if (Fl::event_shift())
                        {
                            if (!mrv::feature_needs_solo_or_later())
                                return 0;
                            return _handleDragSelection();
                        }
                        else
                        {
                            p.isScrubbing = true;
                            if (Fl::event_alt())
                            {
                                float multiplier = p.ui->uiPrefs->AltScrubbingSensitivity->value();
                                scrub(multiplier);
                            }
                            else
                            {
                                scrub();
                            }
                        }
                    }
                    return 1;
                }
                else if (
                    Fl::event_shift() || p.actionMode == ActionMode::kSelection)
                {
                    return _handleDragSelection();
                }
                else
                {
                    draw::Point pnt(_getRasterf());

                    auto player = getTimelinePlayer();
                    if (!player)
                        return 0;

                    auto annotation = player->getAnnotation();
                    if (p.actionMode != ActionMode::kScrub && !annotation)
                        return 0;

                    if (isDrawAction(p.actionMode) &&
                        !p.showAnnotations)
                    {
                        p.showAnnotations = true;
                    }

                    std::shared_ptr< draw::Shape > s;
                    if (annotation)
                        s = annotation->lastShape();

                    switch (p.actionMode)
                    {
                    case ActionMode::kScrub:
                        if (Fl::event_alt())
                        {
                            if (!p.player)
                                return 0;

                            const int X = Fl::event_x() * pixels_per_unit();
                            const float scale = p.ui->uiPrefs->ScrubbingSensitivity->value() * 20;
                            float dx = (X - p.mousePress.x) / scale;

                            if (std::abs(dx) >= 1.0F)
                            {
                                p.isScrubbing = true;
                                _scrub(dx);
                                p.mousePress.x = X;
                            }
                        }
                        else
                        {
                            scrub();
                        }
                        return 1;
                    default:
                        return _handleDragLeftMouseButtonShapes();
                    }
                }
            }
            return ret;
        }

        void TimelineViewport::_startVoiceRecording(const std::shared_ptr<voice::VoiceOver> voice)
        {
            TLRENDER_P();

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
            p.mousePos = _getFocus();
            auto pos = _getRasterf();

            currentMouseData.pos = pos;
            currentVoiceOver = voice;

            voice->clear();
            voice->startRecording();
            Fl::add_timeout(kVoiceTimeout,
                            (Fl_Timeout_Handler)record_mouse_position_cb, this);
            redrawWindows();
#endif
        }

        void TimelineViewport::_stopVoiceRecording(const std::shared_ptr<voice::VoiceOver> voice)
        {
#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
            voice->stopRecording();
            currentVoiceOver.reset();
            redrawWindows();
#endif
        }

        void TimelineViewport::_stopVoicePlaying(const std::shared_ptr<voice::VoiceOver> voice)
        {
#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
            voice->stopPlaying();
            currentVoiceOver.reset();
            redrawWindows();
#endif
        }

        void TimelineViewport::_stopVoiceRecording()
        {
            TLRENDER_P();

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
            if (!p.player)
                return;

            auto annotations = p.player->getVoiceAnnotations();
            if (!annotations.empty())
            {
                for (auto& annotation : annotations)
                {
                    for (auto& voice : annotation->voices)
                    {
                        _stopVoiceRecording(voice);
                    }
                }
            }
#endif
        }

        void TimelineViewport::_stopVoicePlaying()
        {
            TLRENDER_P();

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
            if (!p.player)
                return;

            auto annotations = p.player->getVoiceAnnotations();
            if (!annotations.empty())
            {
                for (auto& annotation : annotations)
                {
                    for (auto& voice : annotation->voices)
                    {
                        _stopVoicePlaying(voice);
                    }
                }
            }
#endif

        }

        int TimelineViewport::_handlePushLeftMouseButton() noexcept
        {
            TLRENDER_P();

            p.playbackMode = timeline::Playback::Stop;

            if (p.player)
                p.playbackMode = p.player->playback();

            int ret = 0;
            if (p.compareOptions.mode == timeline::CompareMode::Wipe)
            {
                ret = _handleCompareWipe();
            }
            else if (p.compareOptions.mode == timeline::CompareMode::Overlay)
            {
                ret = _handleCompareOverlay();
            }

            if (ret == 0)
            {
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
                else
                {
                    if (p.actionMode == ActionMode::kScrub ||
                        p.actionMode == ActionMode::kRotate)
                    {
                        if (!p.isScrubbing && p.player &&
                            p.actionMode == ActionMode::kScrub)
                        {
                            p.isScrubbing = true;
                            p.player->setPlayback(timeline::Playback::Stop,
                                                  p.isScrubbing);
                        }

                        p.lastEvent = FL_PUSH;
                        return 1;
                    }
                    else if (p.actionMode == ActionMode::kVoice)
                    {
#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
                        if (!p.player)
                            return 0;

                        p.mousePos = _getFocus();
                        auto pos = _getRasterf();

                        auto renderSize = getRenderSize();

                        float mult = renderSize.w * 6 / 4096.0 / p.viewZoom / 2;
                        mult = std::clamp(mult, 1.F, 10.F);

                        //
                        // Flag to avoid creation a new annotation if one
                        // is recording or playing.
                        //
                        bool dont_create_annotation = false;
                        auto annotations = p.player->getVoiceAnnotations();
                        if (!annotations.empty())
                        {
                            for (auto& annotation : annotations)
                            {
                                for (auto& voice : annotation->voices)
                                {
                                    auto status = voice->getStatus();
                                    auto center = voice->getCenter();
                                    auto buttonBox = voice->getBBox(mult);

                                    if (status != voice::RecordStatus::Saved &&
                                        status != voice::RecordStatus::Stopped)
                                        dont_create_annotation = true;

                                    if (math::contains(buttonBox, pos))
                                    {
                                        dont_create_annotation = true;

                                        // Mark annotations as unsaved so
                                        // if the user hits Esc it will not
                                        // pop it out of the program.
                                        App::unsaved_annotations = true;

                                        switch(status)
                                        {
                                        case voice::RecordStatus::Stopped:
                                        {
                                            _startVoiceRecording(voice);
                                            break;
                                        }
                                        case voice::RecordStatus::Recording:
                                        {
                                            _stopVoiceRecording(voice);
                                            break;
                                        }
                                        case voice::RecordStatus::Saved:
                                        {
                                            voice->startPlaying();
                                            currentVoiceOver = voice;
                                            Fl::add_timeout(kVoiceTimeout,
                                                            (Fl_Timeout_Handler)play_mouse_position_cb, this);
                                            break;
                                        }
                                        case voice::RecordStatus::Playing:
                                        {
                                            _stopVoicePlaying(voice);
                                            break;
                                        }
                                        default:
                                            return 0;
                                        }
                                        redrawWindows();
                                        return 1;
                                    }
                                }
                            }
                        }

                        if (currentVoiceOver)
                        {
                            switch(currentVoiceOver->getStatus())
                            {
                            case voice::RecordStatus::Recording:
                                currentMouseData.pressed = true;
                                redrawWindows();
                                return 1;
                                break;
                            default:
                                break;
                            }
                        }
                        else
                        {
                            if (dont_create_annotation)
                                return 0;

                            bool allFrames = false;
                            auto annotation = p.player->createVoiceAnnotation(pos, allFrames);
                            auto voice = annotation->voices.back();
                            _startVoiceRecording(voice);
                        }
                        return 1;
#endif
                    }

                    return _handlePushLeftMouseButtonShapes();
                }
            }
            return ret;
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

        void TimelineViewport::handleViewSpinning() noexcept
        {
            TLRENDER_P();
            bool changed = false;
            if (p.viewSpin.x >= kSpinSumX)
            {
                p.viewSpin.x -= kSpinSumX;
                changed = true;
            }
            else if (p.viewSpin.x <= -kSpinSumX)
            {
                p.viewSpin.x += kSpinSumX;
                changed = true;
            }
            else
                p.viewSpin.x = 0.0;

            if (p.viewSpin.y >= kSpinSumY)
            {
                p.viewSpin.y -= kSpinSumY;
                changed = true;
            }
            else if (p.viewSpin.y <= -kSpinSumY)
            {
                p.viewSpin.y += kSpinSumY;
                changed = true;
            }
            else
                p.viewSpin.y = 0.0;

            if (changed)
            {
                _updateViewRotation(p.viewSpin);
                Fl::repeat_timeout(
                    kSpinTimeout, (Fl_Timeout_Handler)handleViewSpinning_cb, this);
            }
        }

        int TimelineViewport::_handleDragMiddleMouseButton() noexcept
        {
            TLRENDER_P();

            set_cursor(FL_CURSOR_MOVE);
            if (p.actionMode == ActionMode::kRotate ||
                (p.actionMode == ActionMode::kScrub && _isEnvironmentMap()))
            {
                p.lastEvent = FL_DRAG;

                const auto& pos = _getFocus();
                int dx = pos.x - p.mousePress.x;

                bool changed = false;
                if (signbit(dx) != signbit(p.rotDir.x) && p.rotDir.x != 0)
                {
                    p.rotDir.x = 0;
                    p.mousePress.x = pos.x;
                    changed = true;
                }

                const float speed = _getZoomSpeedValue();

                if (Fl::event_shift())
                {
                    if (changed)
                        return 0;

                    auto o = p.environmentMapOptions;
                    o.focalLength += dx * speed;
                    p.mousePress = pos;
                    setEnvironmentMapOptions(o);
                }
                else
                {
                    int dy = pos.y - p.mousePress.y;

                    if (signbit(dy) != signbit(p.rotDir.y) && p.rotDir.y != 0)
                    {
                        p.rotDir.y = 0;
                        p.mousePress.y = pos.y;
                        changed = true;
                    }

                    if (changed)
                        return 1;

                    const auto viewportSize = getViewportSize();

                    if (p.environmentMapOptions.spin)
                    {
                        // x takes dy changes
                        p.viewSpin.x += double(-dy * speed) / viewportSize.h * 2;

                        // while y takes dx changes
                        p.viewSpin.y += double(dx * speed) / viewportSize.w * 2;

                        if (p.viewSpin.y > kSpinMaxY)
                            p.viewSpin.y = kSpinMaxY;
                        else if (p.viewSpin.y < -kSpinMaxY)
                            p.viewSpin.y = -kSpinMaxY;

                        if (p.viewSpin.x > kSpinMaxX)
                            p.viewSpin.x = kSpinMaxX;
                        else if (p.viewSpin.x < -kSpinMaxX)
                            p.viewSpin.x = -kSpinMaxX;

                        if (!Fl::has_timeout(
                                (Fl_Timeout_Handler)handleViewSpinning_cb, this))
                        {
                            Fl::add_timeout(
                                kSpinTimeout,
                                (Fl_Timeout_Handler)handleViewSpinning_cb, this);
                        }
                    }
                    else
                    {
                        // x takes dy changes
                        p.viewSpin.x = double(-dy * speed) / viewportSize.h * 2;

                        // while y takes dx changes
                        p.viewSpin.y = double(dx * speed) / viewportSize.w * 2;
                        _updateViewRotation(p.viewSpin);
                    }
                }

                return 1;
            }
            else
            {
                math::Vector2i pos;
                pos.x = p.viewPosMousePress.x + (p.mousePos.x - p.mousePress.x);
                pos.y = p.viewPosMousePress.y + (p.mousePos.y - p.mousePress.y);
                setViewPosAndZoom(pos, p.viewZoom);
            }
            return 1;
        }

        void
        TimelineViewport::_updateViewRotation(const math::Vector2f& spin) noexcept
        {
            TLRENDER_P();

            math::Vector2f rot;
            auto o = p.environmentMapOptions;
            rot.x = o.rotateX + spin.x;
            rot.y = o.rotateY + spin.y;

            if (rot.y > 180.0F)
                rot.y = -180.F - (180.F - rot.y);
            else if (rot.y < -180.0F)
                rot.y = 180.F - (-180.F - rot.y);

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
            TLRENDER_P();

            bool update = _shouldUpdatePixelBar();

            if (update)
            {
                updatePixelBar();
            }
        }

        int TimelineViewport::_popupRMBMenu() noexcept
        {
            TLRENDER_P();

            Fl_Group::current(0);
            p.popupMenu = new Fl_Menu_Button(0, 0, 0, 0);

            p.popupMenu->textsize(14);
            p.popupMenu->type(Fl_Menu_Button::POPUP3);

            p.mousePos = _getFocus();
            auto pos = _getRasterf();

            auto renderSize = getRenderSize();

            float mult = renderSize.w * 6 / 4096.0 / p.viewZoom / 2 * pixels_per_unit();
            mult = std::clamp(mult, 1.F, 10.F);

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
            if (p.player)
            {
                auto annotations = p.player->getVoiceAnnotations();
                if (!annotations.empty())
                {
                    for (auto& annotation : annotations)
                    {
                        for (auto& voice : annotation->voices)
                        {
                            auto center = voice->getCenter();
                            auto buttonBox = voice->getBBox(mult);
                            if (math::contains(buttonBox, pos))
                            {
                                currentVoiceOver = voice;
                                p.popupMenu->add(_("Voice Over/Delete"),
                                                 0,
                                                 (Fl_Callback*)voice_over_delete_cb,
                                                 this);
                                p.popupMenu->add(_("Audio/Clear"), 0,
                                                 (Fl_Callback*)voice_over_clear_cb,
                                                 this);
                                p.popupMenu->add(_("Audio/Append"), 0,
                                                 (Fl_Callback*)voice_over_append_cb,
                                                 this);
                                p.popupMenu->popup();

                                delete p.popupMenu;
                                p.popupMenu = nullptr;
                                return 1;
                            }
                        }
                    }
                }
            }
#endif

            p.ui->uiMain->fill_menu(p.popupMenu);
            p.popupMenu->popup();

            delete p.popupMenu;
            p.popupMenu = nullptr;
            return 1;
        }

        int TimelineViewport::_handlePopupLinkMenu(int event) noexcept
        {
            TLRENDER_P();

            if (p.player)
            {
                p.mousePos = _getFocus();
                auto pos = _getRasterf();
                const auto& renderSize = getRenderSize();

                float mult = renderSize.w * 6 / 4096.0 / p.viewZoom / 2 * pixels_per_unit();
                mult = std::clamp(mult, 1.F, 10.F);

                auto annotation = p.player->getAnnotation();
                if (p.actionMode == ActionMode::kLink && annotation)
                {
                    for (auto& shape : annotation->shapes)
                    {
                        math::Box2f box;
#ifdef VULKAN_BACKEND
                        VKLinkShape* s;
                        if (!(s = dynamic_cast<VKLinkShape*>(shape.get())))
                            continue;
                        box = s->getBBox(mult);
#endif
#ifdef OPENGL_BACKEND
                        GLLinkShape* s;
                        if (!(s = dynamic_cast<GLLinkShape*>(shape.get())))
                            continue;
                        box = s->getBBox(mult);
#endif
#ifdef WEBGPU_BACKEND
                        // WGPULinkShape* s;
                        // if (!(s = dynamic_cast<WGPULinkShape*>(shape.get())))
                        //     continue;
                        // box = s->getBBox(mult);
#endif
                        if (math::contains(box, pos))
                        {
                            if (Fl::event_button1())
                            {
#ifdef WEBGPU_BACKEND           // \@wmrv2
                                return 0;
#else
                                return s->handle(event);
#endif
                            }
                            else
                            {
                                currentLink = shape;

#ifndef WEBGPU_BACKEND           // \@wmrv2
                                Fl_Group::current(0);
                                p.popupMenu = new Fl_Menu_Button(0, 0, 0, 0);
                                p.popupMenu->textsize(14);
                                p.popupMenu->type(Fl_Menu_Button::POPUP3);
                                p.popupMenu->add(
                                    _("Link/Open"),
                                    0,
                                    (Fl_Callback*)link_open_cb,
                                    s);
                                p.popupMenu->add(
                                    _("Link/Edit"),
                                    0,
                                    (Fl_Callback*)link_edit_cb,
                                    s);
                                p.popupMenu->add(
                                    _("Link/Delete"), 0,
                                    (Fl_Callback*)link_delete_cb,
                                    this);
                                p.popupMenu->popup();
#endif
                                return 1;
                            }
                        }
                    }
                }
            }
            return 0;
        }

        int TimelineViewport::handle(int event)
        {
            TLRENDER_P();

#ifdef DEBUG_EVENTS
            bool primary = true;
            if (p.ui->uiSecondary && p.ui->uiSecondary->viewport() == this)
                primary = false;

            if (event != FL_MOVE && event != FL_NO_EVENT)
            {
                LOG_STATUS("EVENT=" << fl_eventnames[event]);
                LOG_INFO("FOCUS=" << Fl::focus());
                LOG_INFO("BELOWMOUSE? " << (Fl::belowmouse() == this));
            }
#endif

            int ret = BACKEND_SUPER_CLASS::handle(event);
            if ((event == FL_KEYDOWN || event == FL_KEYUP ||
                 (event == FL_PUSH && ret == 1)) &&
                Fl::focus() != this)
            {
                return ret;
            }

            p.event_x = Fl::event_x();
            p.event_y = Fl::event_y();

#ifdef VULKAN_BACKEND
            ret = 0;
            if (p.multilineText)
            {
                switch(event)
                {
                case FL_ENTER:
                case FL_FOCUS:
                    set_cursor(FL_CURSOR_CROSS);
                    return 1;
                case FL_LEAVE:
                case FL_UNFOCUS:
                    set_cursor(FL_CURSOR_DEFAULT);
                    return 1;
                case Fl::Pen::HOVER:
                case FL_MOVE:
                {
                    p.mousePos = _getFocus();
                    const math::Vector2i pos = _getRaster();
                    const math::Vector2i widget = p.multilineText->box.min;
                    if (pos.x >= widget.x && pos.x <= widget.x + 10 &&
                        pos.y >= widget.y && pos.y <= widget.y + 10)
                    {
                        set_cursor(FL_CURSOR_ARROW);
                    }
                    else
                    {
                        if (math::contains(p.multilineText->box, pos))
                            set_cursor(FL_CURSOR_INSERT);
                        else
                            set_cursor(FL_CURSOR_CROSS);
                    }


                    return 1;
                }
                case FL_NO_EVENT:
                default:
                    break;
                }
                // Handle a virtual FL_PASTE event that will get sent
                // to the multilineText widget.
                // If we have a text widget, don't swallow key presses
                unsigned rawkey = Fl::event_key();
#if defined(FLTK_USE_WAYLAND)
                if (rawkey >= 'A' && rawkey <= 'Z')
                {
                    rawkey = tolower(rawkey);
                }
#endif
                if (event == FL_KEYBOARD && Fl::event_ctrl() && rawkey == 'v')
                {
                    Fl::paste(*this, 1);
                    return 1;
                }
                if (event == FL_PUSH && Fl::event_button2())
                {
                    p.mousePos = _getFocus();
                    const math::Vector2i pos = _getRaster();
                    if (math::contains(p.multilineText->box, pos))
                    {
                        Fl::paste(*this, 0);
                        return 1;
                    }
                }

                const math::Vector2i pos = _getRaster();
                if (!math::contains(p.multilineText->box, pos))
                {
                    auto settings = App::app->settings();
                    const auto& renderSize = getRenderSize();
                    float pct = renderSize.h / 1024.F;
                    if (pct < 1.F) pct = 1.F;

                    bool got_key = false;
                    int fontSize = settings->getValue<int>(kFontSize);
                    if (kPenSizeMore.match(rawkey))
                    {
                        ++fontSize;
                        got_key = true;
                    }
                    else if (kPenSizeLess.match(rawkey))
                    {
                        --fontSize;
                        got_key = true;
                    }

                    if (got_key)
                    {
                        fontSize = std::clamp(fontSize, 8, 120);
                        settings->setValue(kFontSize, fontSize);

                        p.multilineText->fontSize = fontSize * pct * pixels_per_unit();
                        if (panel::annotationsPanel)
                            panel::annotationsPanel->refresh();
                        redrawWindows();
                        return 1;
                    }
                }

                ret = p.multilineText->handle(event);
                if (ret)
                {
                    redrawWindows();
                    return ret;
                }
            }
#endif

            switch (event)
            {
            case FL_FOCUS:
                return 1;
            case Fl::Pen::ENTER:
                p.lastCursor = FL_CURSOR_NONE;
                p.lastEvent = 0;
                _updateCursor();
                _updatePixelBar();
                updateCoords();
                redraw();
                return 1;
            case Fl::Pen::TOUCH:
            {
#if FLTK_HAVE_PEN_SUPPORT
                // Pen tip or eraser just touched the surface.
                if (Fl::event_state(FL_CTRL) ||
                    Fl::Pen::event_state(Fl::Pen::State::BUTTON0))
                    return _popupRMBMenu();
                p.pressure = Fl::Pen::event_pressure();
                const bool eraserTip =
                    Fl::Pen::event_state(Fl::Pen::State::ERASER_DOWN);
                if (Fl::Pen::event_state(Fl::Pen::State::TIP_DOWN))
                    p.sawPenTip = true; // a real pen tip exists
                p.eraserActive = eraserTip && p.sawPenTip;    // see note below
#else
                p.pressure = 1.F;
#endif
#ifdef VULKAN_BACKEND
                if (p.multilineText)
                {
                    const math::Vector2i pos = _getRaster();
                    auto widget = p.multilineText->box.min;
                    if (pos.x >= widget.x && pos.x <= widget.x + 15 &&
                        pos.y >= widget.y && pos.y <= widget.y + 15)
                    {
                        return acceptMultilineInput();
                    }
                    else
                    {
                        if (math::contains(p.multilineText->box, pos))
                        {
                            int ret = p.multilineText->handle_mouse_click(event, pos);
                            redrawWindows();
                            return 1;
                        }
                    }
                }
#endif
                p.mousePos = _getFocus();
                p.mousePress = p.mousePos;
                ret = _handlePushLeftMouseButton();
                _updatePixelBar();
                return ret;
            }
            case Fl::Pen::DRAW:
            {
                float oldPressure = p.pressure;
#if FLTK_HAVE_PEN_SUPPORT
                float pressure = Fl::Pen::event_pressure();
                if (pressure <= 0.F)
                    return 1;
                p.pressure = pressure;
#else
                p.pressure = 1.F;
#endif
                math::Vector2i oldPos = p.mousePos;
                p.mousePos = _getFocus();

                int length2 = math::length2(p.mousePos - oldPos);
                float width = _getPenSize();
                if (length2 < width && p.pressure < oldPressure)
                    p.pressure = oldPressure;

                _handleDragLeftMouseButton();
                _updatePixelBar();
                return 1;
            }
            case FL_ENTER:
            {
                p.lastEvent = 0;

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
                _updateCursor();
                _updatePixelBar();
                updateCoords();
                redraw();
                return 1;
                break;
            }
            case FL_UNFOCUS:
            case Fl::Pen::LEAVE:
            case FL_LEAVE:
            {
                p.lastEvent = 0;
                p.lastCursor = FL_CURSOR_NONE;

                const float NaN = std::numeric_limits<float>::quiet_NaN();
                image::Color4f rgba(NaN, NaN, NaN, NaN);
                _updatePixelBar(rgba);

                set_cursor(FL_CURSOR_DEFAULT);

                redraw(); // to clear the drawing cursor
                return 1;
                break;
            }
            case FL_PUSH:
            {
                p.eraserActive = false;

#ifdef VULKAN_BACKEND
                if (p.multilineText)
                {
                    const math::Vector2i pos = _getRaster();
                    auto widget = p.multilineText->box.min;
                    if (pos.x >= widget.x && pos.x <= widget.x + 15 &&
                        pos.y >= widget.y && pos.y <= widget.y + 15)
                    {
                        return acceptMultilineInput();
                    }
                    else
                    {
                        if (math::contains(p.multilineText->box, pos))
                        {
                            int ret = p.multilineText->handle_mouse_click(event, pos);
                            redrawWindows();
                            return 1;
                        }
                    }
                }
#endif

                int ret = _handlePopupLinkMenu(event);
                if (ret) return ret;

                p.mousePress = _getFocus();
                if (!children() && Fl::focus() != this && Fl::event_button1())
                {
                    take_focus();
                }

                if (Fl::event_button1())
                {
                    if (Fl::event_ctrl())
                    {
                        p.viewPosMousePress = p.viewPos;
                        return 1;
                    }

                    return _handlePushLeftMouseButton();
                }
                else if (Fl::event_button2())
                {
                    p.viewPosMousePress = p.viewPos;
                    if (p.actionMode == ActionMode::kRotate)
                    {
                        p.lastEvent = FL_PUSH;
                        return 1;
                    }
                }
                else if (Fl::event_button3())
                {
                    if (Fl::event_alt())
                    {
                        p.last_x = p.event_x;
                        return 1;
                    }

                    auto time = std::chrono::high_resolution_clock::now();
                    p.presentationTime = time;

                    set_cursor(FL_CURSOR_DEFAULT);

                    _popupRMBMenu();

                    _updateCursor();
                }
                return 1;
            }
            case Fl::Pen::HOVER:
            case FL_MOVE:
            {
                p.lastCursor = FL_CURSOR_NONE;
                _updateCursor();
                updateCoords();
                // If we are drawing or erasing, draw the cursor
                if (p.actionMode != ActionMode::kScrub &&
                    p.actionMode != ActionMode::kSelection &&
                    p.actionMode != ActionMode::kText &&
                    p.actionMode != ActionMode::kRotate)
                {
                    if (currentVoiceOver)
                    {
                        p.mousePos = _getFocus();

                        const math::Vector2f& pnt = _getRasterf();
                        currentMouseData.pos = pnt;
                    }

                    redrawWindows();
                }

                if (p.player && p.actionMode == ActionMode::kLink)
                {

                    auto annotation = p.player->getAnnotation();
                    if (annotation)
                    {
                        bool found = false;

                        const math::Vector2f& pos = _getRasterf();
                        const auto& renderSize = getRenderSize();

                        float mult = renderSize.w * 6 / 4096.0 / p.viewZoom / 2 * pixels_per_unit();
                        mult = std::clamp(mult, 1.F, 10.F);

                        for (auto& shape : annotation->shapes)
                        {
                            math::Box2f box;
#ifdef VULKAN_BACKEND
                            VKLinkShape* s;
                            if (!(s = dynamic_cast<VKLinkShape*>(shape.get())))
                                continue;
                            box = s->getBBox(mult);
#endif
#ifdef OPENGL_BACKEND
                            GLLinkShape* s;
                            if (!(s = dynamic_cast<GLLinkShape*>(shape.get())))
                                continue;
                            box = s->getBBox(mult);
#endif
#ifdef WEBGPU_BACKEND        // \@wmrv2
#endif
                            if (math::contains(box, pos))
                            {
                                found = true;

                                int X, Y;

                                X = Fl::event_x_root();
                                Y = Fl::event_y_root();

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
                                if (!s->title.empty())
                                    p.tooltip->copy_label(s->title);
                                else
                                    p.tooltip->copy_label(s->url);
#endif
                                if (!p.tooltip->shown() ||
                                    !p.tooltip->visible())
                                    p.tooltip->show();
                                break;
                            }
                        }

                        if (!found && p.tooltip)
                        {
                            p.tooltip->hide();
                        }
                    }
                }

                if (p.presentation)
                {
                    p.presentationTime = std::chrono::high_resolution_clock::now();
                }
                _updatePixelBar();
                return 1;
            }
            case Fl::Pen::LIFT:
            case FL_RELEASE:
            {
                p.lastCursor = FL_CURSOR_NONE;
                _updateCursor();
                p.eraserActive = false;

                if (p.actionMode == ActionMode::kPolygon ||
                    p.actionMode == ActionMode::kFilledPolygon)
                    return 1;

                if (p.actionMode == ActionMode::kScrub ||
                    p.actionMode == ActionMode::kRotate)
                {
                    p.rotDir.x = p.rotDir.y = 0;

                    if (p.lastEvent == FL_DRAG &&
                        Fl::event_button() == FL_LEFT_MOUSE)
                    {
                        p.lastEvent = 0;

                        if (!Fl::event_shift())
                        {
                            p.isScrubbing = false;
                            if (!p.player)
                                return 1;
                            p.player->setPlayback(p.playbackMode);

                            panel::redrawThumbnails();
                        }
                    }
                    else
                    {
                        if (p.lastEvent == FL_PUSH &&
                            Fl::event_button() == FL_LEFT_MOUSE &&
                            p.actionMode == ActionMode::kScrub)
                        {
                            if (p.ui->uiPrefs->SingleClickPlayback->value())
                            {
                                p.lastEvent = 0;
                                if (!p.player)
                                    return 1;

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
                }
                else if (
                    p.actionMode == ActionMode::kDraw ||
                    p.actionMode == ActionMode::kArrow ||
                    p.actionMode == ActionMode::kRectangle ||
                    p.actionMode == ActionMode::kCircle ||
                    p.actionMode == ActionMode::kErase)
                {
                    auto player = getTimelinePlayer();
                    if (!player)
                        return 1;

                    auto annotation = player->getAnnotation();
                    if (p.actionMode != ActionMode::kScrub && !annotation)
                        return 1;

                    std::shared_ptr< draw::Shape > s;
                    if (annotation)
                        s = annotation->lastShape();

                    p.lastEvent = 0;

                    if (_handleReleaseLeftMouseButtonShapes())
                        return 1;

                    if (!s->laser)
                        return 1;

#ifdef MRV2_NETWORK
                    tcp->pushMessage("Laser Fade", 0);
#endif
                    LaserFadeData* laserData = new LaserFadeData;
                    laserData->view = reinterpret_cast<MyViewport*>(this);
                    laserData->annotation = annotation;
                    laserData->shape = s;

                    Fl::add_timeout(
                        kLaserFadeTimeout, (Fl_Timeout_Handler)laserFade_cb,
                        laserData);
                }
                else if (p.actionMode == ActionMode::kVoice)
                {
                    currentMouseData.pressed = false;
                }
                p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
                return 1;
            }
            case FL_DRAG:
            {
                p.mousePos = _getFocus();
                if (Fl::event_button1())
                {
                    const math::Vector2i pos = _getRaster();

#ifdef VULKAN_BACKEND
                    if (p.multilineText &&
                        math::contains(p.multilineText->box, pos))
                    {
                        int ret = p.multilineText->handle_mouse_click(event, pos);
                        if (ret)
                        {
                            redrawWindows();
                            return ret;
                        }
                    }
#endif

                    if (Fl::event_ctrl())
                    {
                        return _handleDragMiddleMouseButton();
                    }
                    else
                    {
                        int ret = _handleDragLeftMouseButton();
                        _updatePixelBar();
                        return ret;
                    }
                }
                else if (Fl::event_button2())
                {
                    return _handleDragMiddleMouseButton();
                }
                else if (Fl::event_button3())
                {
                    if (Fl::event_alt())
                    {
                        int step = 8;
                        const float speed = _getZoomSpeedValue() / 4.0 / step;

                        int dx = p.last_x - p.event_x;
                        if (abs(dx) < step)
                            return 1;

                        p.last_x = p.event_x;

                        float change = 1.0F;
                        float factor = dx * speed;
                        if (dx > 0)
                        {
                            change += factor;
                            change = 1.0F / change;
                        }
                        else
                        {
                            change -= factor;
                        }

                        float zoom = viewZoom() * change;
                        if (zoom < 0.01F)
                            zoom = 0.01F;
                        else if (zoom > 120.F)
                            zoom = 120.F;

                        setViewZoom(zoom, p.mousePress);
                    }
                }
                updateCoords();
                redrawWindows();
                return 1;
            }
            case FL_MOUSEWHEEL:
            {
                if (Fl::belowmouse() != this)
                    return 0;

                float dy = Fl::event_dy();
                const float speed = _getZoomSpeedValue();
                if (_isEnvironmentMap())
                {
                    auto o = _p->environmentMapOptions;
                    o.focalLength += dy;
                    setEnvironmentMapOptions(o);
                    redrawWindows();
                }
                else
                {
                    if (Fl::event_ctrl())
                    {
                        if (!p.player)
                            return 1;
                        _scrub(-dy);
                    }
                    else
                    {
                        float change = 1.0f;
                        float factor = dy * speed;
                        if (dy > 0)
                        {
                            change += factor;
                            change = 1.0f / change;
                        }
                        else
                        {
                            change -= factor;
                        }
                        float zoom = viewZoom() * change;
                        setViewZoom(zoom, _getFocus());
                    }
                }
                return 1;
            }
            case FL_KEYBOARD:
            {
                // If we have a text widget, don't swallow key presses
                unsigned rawkey = Fl::event_key();
#if defined(FLTK_USE_WAYLAND)
                if (rawkey >= 'A' && rawkey <= 'Z')
                {
                    rawkey = tolower(rawkey);
                }
#endif
#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
                if (currentVoiceOver)
                {
                    switch(rawkey)
                    {
                    case FL_Escape:
                        switch(currentVoiceOver->getStatus())
                        {
                        case voice::RecordStatus::Recording:
                        {
                            int ok = fl_choice(_("Really cancel voice over recording?"),
                                               _("Cancel"), _("Record Again"),
                                               _("Delete"), nullptr);
                            switch(ok)
                            {
                            case 0: // Cancel
                                _stopVoiceRecording(currentVoiceOver);
                                break;
                            case 1: // Record again
                                _startVoiceRecording(currentVoiceOver);
                                break;
                            case 2: // Delete
                            default:
                                voice_over_delete_cb(nullptr, this);
                                break;
                            }
                            return 1;
                            break;
                        }
                        case voice::RecordStatus::Playing:
                            _stopVoicePlaying(currentVoiceOver);
                            return 1;
                            break;
                        default:
                            break;
                        }
                        break;
                    case FL_Enter:
                        switch(currentVoiceOver->getStatus())
                        {
                        case voice::RecordStatus::Recording:
                            _stopVoiceRecording(currentVoiceOver);
                            return 1;
                            break;
                        case voice::RecordStatus::Playing:
                            _stopVoicePlaying(currentVoiceOver);
                            return 1;
                            break;
                        default:
                            break;
                        }
                        break;
                    default:
                        break;
                    }
                }
#endif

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
                else if (kExposureMore.match(rawkey))
                {
                    p.ui->uiExposureMore->do_callback();
                    return 1;
                }
                else if (kExposureLess.match(rawkey))
                {
                    p.ui->uiExposureLess->do_callback();
                    return 1;
                }
                else if (kGammaMore.match(rawkey))
                {
                    float gamma = p.ui->uiGamma->value();
                    p.ui->uiGamma->value(gamma + 0.1f);
                    p.ui->uiGamma->do_callback();
                    return 1;
                }
                else if (kGammaLess.match(rawkey))
                {
                    float gamma = p.ui->uiGamma->value();
                    gamma -= 0.1F;
                    if (gamma < 0.1F)
                        gamma = 0.1F;
                    p.ui->uiGamma->value(gamma);
                    p.ui->uiGamma->do_callback();
                    return 1;
                }
                else if (kSaturationLess.match(rawkey))
                {
                    float saturation = p.ui->uiSaturation->value();
                    saturation -= 0.1F;
                    if (saturation < 0.F)
                        saturation = 0.F;
                    p.ui->uiSaturation->value(saturation);
                    p.ui->uiSaturation->do_callback();
                    return 1;
                }
                else if (kSaturationMore.match(rawkey))
                {
                    float saturation = p.ui->uiSaturation->value();
                    p.ui->uiSaturation->value(saturation + 0.1F);
                    p.ui->uiSaturation->do_callback();
                    return 1;
                }
                else if (kToggleEditMode.match(rawkey))
                {
                    p.ui->uiEdit->do_callback();
                    return 1;
                }
                else if (kToggleToolBar.match(rawkey))
                {
                    toggle_action_tool_bar(nullptr, p.ui);
                    save_ui_state(p.ui, p.ui->uiToolsGroup);
                    return 1;
                }
                else if (kShapeFrameStepFwd.match(rawkey))
                {
                    next_annotation_cb(nullptr, p.ui);
                    return 1;
                }
                else if (kShapeFrameStepBack.match(rawkey))
                {
                    previous_annotation_cb(nullptr, p.ui);
                    return 1;
                }
                else if (kFitScreen.match(rawkey))
                {
                    frameView();
                    return 1;
                }
                else if (kResizeMainWindow.match(rawkey))
                {
                    resizeWindow();
                    return 1;
                }
                else if (kCenterImage.match(rawkey))
                {
                    centerView();
                    return 1;
                }
                else if (kTextMode.match(rawkey))
                {
                    setActionMode(ActionMode::kText);
                    return 1;
                }
                else if (kScrubMode.match(rawkey))
                {
                    // Sect actionMode to selection to make sure it is
                    // cleared in case it was active.
                    p.actionMode = ActionMode::kSelection;
                    setActionMode(ActionMode::kScrub);
                    return 1;
                }
                else if (kDrawMode.match(rawkey))
                {
                    setActionMode(ActionMode::kDraw);
                    return 1;
                }
                else if (kEraseMode.match(rawkey))
                {
                    setActionMode(ActionMode::kErase);
                    return 1;
                }
                else if (kPolygonMode.match(rawkey))
                {
                    setActionMode(ActionMode::kPolygon);
                    return 1;
                }
                else if (kArrowMode.match(rawkey))
                {
                    setActionMode(ActionMode::kArrow);
                    return 1;
                }
                else if (kCircleMode.match(rawkey))
                {
                    setActionMode(ActionMode::kCircle);
                    return 1;
                }
                else if (kRectangleMode.match(rawkey))
                {
                    setActionMode(ActionMode::kRectangle);
                    return 1;
                }
                else if (kVoiceMode.match(rawkey))
                {
                    setActionMode(ActionMode::kVoice);
                    return 1;
                }
                else if (kLinkMode.match(rawkey))
                {
                    setActionMode(ActionMode::kLink);
                    return 1;
                }
                else if (
                    (p.actionMode != ActionMode::kScrub &&
                     p.actionMode != ActionMode::kSelection &&
                     p.actionMode != ActionMode::kText) &&
                    kPenSizeMore.match(rawkey))
                {
                    auto settings = App::app->settings();
                    std_any value;
                    value = settings->getValue<std::any>(kPenSize);
                    int v = std_any_empty(value) ? 12 : std_any_cast<int>(value);
                    ++v;
                    settings->setValue(kPenSize, v);
                    redrawWindows();
                    return 1;
                }
                else if (
                    (p.actionMode != ActionMode::kScrub &&
                     p.actionMode != ActionMode::kSelection &&
                     p.actionMode != ActionMode::kText) &&
                    kPenSizeLess.match(rawkey))
                {
                    auto settings = App::app->settings();
                    std_any value;
                    value = settings->getValue<std::any>(kPenSize);
                    int v = std_any_empty(value) ? 12 : std_any_cast<int>(value);
                    --v;
                    settings->setValue(kPenSize, v);
                    redrawWindows();
                    return 1;
                }
                else if (kAreaMode.match(rawkey))
                {
                    setActionMode(ActionMode::kSelection);
                    return 1;
                }
                else if (kPlayDirection.match(rawkey))
                {
                    togglePlayback();
                    return 1;
                }
                else if (kPlayFwd.match(rawkey))
                {
                    playForwards();
                    return 1;
                }
                else if (kPlayBack.match(rawkey))
                {
                    playBackwards();
                    return 1;
                }
                else if (kFrameStepFwd.match(rawkey))
                {
                    frameNext();
                    return 1;
                }
                else if (kFrameStepBack.match(rawkey))
                {
                    framePrev();
                    return 1;
                }
                else if (kRedoDraw.match(rawkey))
                {
                    redo();
                    return 1;
                }
                else if (kUndoDraw.match(rawkey))
                {
                    undo();
                    return 1;
                }
                else if (kToggleMuteAudio.match(rawkey))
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
                else if (kZoomIn.match(rawkey))
                {
                    setViewZoom(viewZoom() * 2, _getFocus());
                    return 1;
                }
                else if (kZoomOut.match(rawkey))
                {
                    setViewZoom(viewZoom() * 0.5, _getFocus());
                    return 1;
                }
                else if (kSwitchPenColor.match(rawkey))
                {
                    flip_pen_color_cb(nullptr, p.ui);
                    return 1;
                }
                else if (kPreviousChannel.match(rawkey))
                {
                    previous_channel_cb(nullptr, p.ui);
                    return 1;
                }
                else if (kNextChannel.match(rawkey))
                {
                    next_channel_cb(nullptr, p.ui);
                    return 1;
                }
                else if (kPreviousImage.match(rawkey))
                {
                    previous_file_cb(nullptr, p.ui);
                    return 1;
                }
                else if (kNextImage.match(rawkey))
                {
                    next_file_cb(nullptr, p.ui);
                    return 1;
                }
                else if (kPreviousImageLimited.match(rawkey))
                {
                    previous_file_limited_cb(nullptr, p.ui);
                    return 1;
                }
                else if (kNextImageLimited.match(rawkey))
                {
                    next_file_limited_cb(nullptr, p.ui);
                    return 1;
                }
                else if (
                    !Fl::event_state(FL_SHIFT) && !Fl::event_state(FL_ALT) &&
                    !Fl::event_state(FL_META) &&
                    (rawkey >= kZoomMin.key && rawkey <= kZoomMax.key))
                {
                    if (rawkey == kZoomMin.key)
                    {
                        viewZoom1To1();
                    }
                    else
                    {
                        float z = (float)(rawkey - kZoomMin.key);
                        if (Fl::event_state(FL_CTRL))
                            z = 1.0f / z;
                        setViewZoom(z, _getFocus());
                    }
                    return 1;
                }

                bool primary = true;
                if (p.ui->uiSecondary &&
                    p.ui->uiSecondary->viewport() ==
                    reinterpret_cast<MyViewport*>(this))
                    primary = false;

                if (!p.ui->uiMenuGroup->visible() || !primary)
                {
                    ret = p.ui->uiMenuBar->handle(FL_SHORTCUT);
                }

#ifdef _WIN32
                // Swallow Left Alt key presses, as Windows try to focus on the
                // menus.
                if (rawkey == FL_Alt_L)
                    return 1;
#endif

                return ret;
                break;
            }
            case FL_DND_ENTER:
            case FL_DND_LEAVE:
            case FL_DND_DRAG:
            case FL_DND_RELEASE:
            {
                return 1;
            }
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

        void TimelineViewport::dragAndDrop(const std::string& text) noexcept
        {
            TLRENDER_P();

            std::vector<std::string> loadFiles;
            auto tmpFiles = string::split(text, '\n');

            for (auto file : tmpFiles)
            {
                if (!file::isNetwork(file))
                {
                    size_t pos = file.find("://");
                    if (pos != std::string::npos)
                        file = file.substr(pos + 3, file.size());

                    if (file.empty())
                        continue;

#ifdef __linux__
                    // Nautilus returns files with spaces in html ( %20% ) format.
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
                    loadFiles.insert(loadFiles.end(), movies.begin(), movies.end());
                    loadFiles.insert(
                        loadFiles.end(), sequences.begin(), sequences.end());
                    loadFiles.insert(loadFiles.end(), audios.begin(), audios.end());
                    continue;
                }
                else
                {
                    // Google Chrome will shorten out URLs when they are https.
                    const file::Path path(file);
                    if (!file::isReadable(file) && file::isValidType(path))
                    {
                        file = "https://" + file;
                    }

                    loadFiles.push_back(file);
                }
            }

            open_files_cb(loadFiles, p.ui);
        }


        void
        TimelineViewport::_clampSelectionArea(math::Vector2i& pos) const noexcept
        {
            TLRENDER_P();

            auto renderSize = getRenderSize();
            if (pos.x < 0)
                pos.x = 0;
            if (pos.y < 0)
                pos.y = 0;

            if (pos.x >= renderSize.w)
                pos.x = renderSize.w - 1;
            if (pos.y >= renderSize.h)
                pos.y = renderSize.h - 1;
        }

    } // namespace BACKEND_NAMESPACE

} // namespace mrv
