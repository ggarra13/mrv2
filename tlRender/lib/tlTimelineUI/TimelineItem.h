// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// Copyright (c) 2024-Present Gonzalo Garramuño
// All rights reserved.

#pragma once

#include "IBasicItem.h"

#include <tlTimeline/Edit.h>
#include <tlTimeline/Player.h>

#include <cmath>
#include <vector>

namespace tl
{
    namespace gl
    {
        class GLFWWindow;
    }

    namespace timelineui
    {
        //! Track types.
        enum class TrackType { kNone, Video, Audio };

        // Round a time to the nearest whole frame at the given (video) rate.
        inline OTIO_NS::RationalTime roundToFrame(
            const OTIO_NS::RationalTime& t, const double rate)
        {
            return OTIO_NS::RationalTime(t.rescaled_to(rate)).round();
        }

        //! Timeline item.
        //!
        class TimelineItem : public IItem
        {
        protected:
#ifdef OPENGL_BACKEND
            void _init(
                const std::shared_ptr<system::Context>&,
                const std::shared_ptr<timeline::Timeline>&,
                const std::shared_ptr<timeline::Player>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>& stack,
                double scale,
                const ItemOptions&,
                const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                const std::shared_ptr<gl::GLFWWindow>&,
                const std::shared_ptr<IWidget>& parent);

            TimelineItem();
#elif defined(VULKAN_BACKEND)
            void _init(
                const std::shared_ptr<system::Context>& context,
                const std::shared_ptr<timeline::Timeline>&,
                const std::shared_ptr<timeline::Player>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>& stack,
                double scale, const ItemOptions&, const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                const std::shared_ptr<IWidget>& parent);

            TimelineItem(Fl_Vk_Context&);
#elif defined(WEBGPU_BACKEND)
            void _init(
                const std::shared_ptr<system::Context>& context,
                const std::shared_ptr<timeline::Timeline>&,
                const std::shared_ptr<timeline::Player>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>& stack,
                double scale, const ItemOptions&, const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                const std::shared_ptr<IWidget>& parent);

            TimelineItem(Fl_WebGPU_Context&);
#else
#    error "Unknown backend"
#endif

        public:
            virtual ~TimelineItem();

#ifdef OPENGL_BACKEND
            //! Create a new item.
            static std::shared_ptr<TimelineItem> create(
                const std::shared_ptr<system::Context>&,
                const std::shared_ptr<timeline::Player>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>&,
                double scale, const ItemOptions&, const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                const std::shared_ptr<gl::GLFWWindow>&,
                const std::shared_ptr<IWidget>& parent = nullptr);

            //! Create a new item for a timeline that is not being played.
            //!
            //! For showing a timeline alongside the one being played -- an
            //! earlier version of it, say. It cannot be scrubbed: there is
            //! nothing to seek.
            static std::shared_ptr<TimelineItem> create(
                const std::shared_ptr<system::Context>&,
                const std::shared_ptr<timeline::Timeline>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>& stack,
                double scale,
                const ItemOptions&,
                const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                const std::shared_ptr<gl::GLFWWindow>&,
                const std::shared_ptr<IWidget>& parent = nullptr);
#endif

#ifdef VULKAN_BACKEND
            //! Create a new item.
            static std::shared_ptr<TimelineItem> create(
                const std::shared_ptr<system::Context>&,
                const std::shared_ptr<timeline::Player>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>&,
                double scale, const ItemOptions&, const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                Fl_Vk_Context& ctx,
                const std::shared_ptr<IWidget>& parent = nullptr);

            //! Create a new item for a timeline that is not being played.
            //!
            //! For showing a timeline alongside the one being played -- an
            //! earlier version of it, say. It cannot be scrubbed: there is
            //! nothing to seek.
            static std::shared_ptr<TimelineItem> create(
                const std::shared_ptr<system::Context>&,
                const std::shared_ptr<timeline::Timeline>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>& stack,
                double scale,
                const ItemOptions&,
                const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                Fl_Vk_Context& ctx,
                const std::shared_ptr<IWidget>& parent = nullptr);
#endif

#ifdef WEBGPU_BACKEND
            //! Create a new item.
            static std::shared_ptr<TimelineItem> create(
                const std::shared_ptr<system::Context>&,
                const std::shared_ptr<timeline::Player>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>&,
                double scale, const ItemOptions&, const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                Fl_WebGPU_Context& ctx,
                const std::shared_ptr<IWidget>& parent = nullptr);

            //! Create a new item for a timeline that is not being played.
            //!
            //! For showing a timeline alongside the one being played -- an
            //! earlier version of it, say. It cannot be scrubbed: there is
            //! nothing to seek.
            static std::shared_ptr<TimelineItem> create(
                const std::shared_ptr<system::Context>&,
                const std::shared_ptr<timeline::Timeline>&,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Stack>& stack,
                double scale,
                const ItemOptions&,
                const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                Fl_WebGPU_Context& ctx,
                const std::shared_ptr<IWidget>& parent = nullptr);
#endif
            //! Set whether the timeline is editable.
            void setEditable(bool);

            //! Set the action mode.
            void setEditMode(const timeline::EditMode);

            //! Set whether playback stops when scrubbing.
            void setStopOnScrub(bool);

            //! Returns whether a clip is getting dragged.
            bool isDraggingClip() const;

            //! Sets a callback for inserting items
            void setMoveCallback(const std::function<void(
                                     const std::vector<timeline::MoveData>&)>&);

            //! Observe whether scrubbing is in progress.
            std::shared_ptr<observer::IValue<bool> > observeScrub() const;

            //! Observe time scrubbing.
            std::shared_ptr<observer::IValue<otime::RationalTime> >
            observeTimeScrub() const;

            //! Set the frame markers.
            void setFrameMarkers(const std::vector<int>&);

            //! Get the minimum height.
            int getMinimumHeight() const;

            void setDisplayOptions(const DisplayOptions&) override;

            //! Set whether the item reserves room at the top for the ruler.
            //! Only the first item in a TimelineWidget should; the ruler is
            //! drawn once over the top of the viewport.
            void setRulerSpace(bool);

            void setGeometry(const math::Box2i&) override;
            void sizeHintEvent(const ui::SizeHintEvent&) override;
            void
            drawOverlayEvent(const math::Box2i&, const ui::DrawEvent&) override;
            void mouseMoveEvent(ui::MouseMoveEvent&) override;
            void mousePressEvent(ui::MouseClickEvent&) override;
            void mouseReleaseEvent(ui::MouseClickEvent&) override;
            // void keyPressEvent(ui::KeyEvent&) override;
            // void keyReleaseEvent(ui::KeyEvent&) override;

            std::vector<timeline::MoveData> getSelectedItems() const;
            std::vector<timeline::MoveData> getSelectedTransitions() const;

            //! Select the clips and gaps described by the move data, as
            //! returned by getSelectedItems(). Only fromTrack and fromIndex
            //! are used. This replaces the selected clips and gaps and keeps
            //! the selected transitions. Entries that match nothing, or are
            //! on a hidden track, are ignored.
            void setSelectedItems(const std::vector<timeline::MoveData>&);

            //! Like setSelectedItems(), for transitions.
            void
            setSelectedTransitions(const std::vector<timeline::MoveData>&);

        protected:
            void _timeUnitsUpdate() override;

            void _releaseMouse() override;

#ifdef VULKAN_BACKEND
            Fl_Vk_Context& ctx;
#endif

#ifdef WEBGPU_BACKEND
            Fl_WebGPU_Context& ctx;
#endif

        private:
            bool _isTrackVisible(int) const;
            void _setSelected(
                const std::vector<timeline::MoveData>&, bool transitions);

            void _mouseMoveEventFill(ui::MouseMoveEvent&);
            void _mouseMoveEventMove(ui::MouseMoveEvent&);
            void _mouseMoveEventRipple(ui::MouseMoveEvent&);
            void _mouseMoveEventRoll(ui::MouseMoveEvent&);
            void _mouseMoveEventSlice(ui::MouseMoveEvent&);
            void _mouseMoveEventSlide(ui::MouseMoveEvent&);
            void _mouseMoveEventSlip(ui::MouseMoveEvent&);
            void _mouseMoveEventTrim(ui::MouseMoveEvent&);

            void _mouseReleaseEventFill(ui::MouseClickEvent&);
            void _mouseReleaseEventMove(ui::MouseClickEvent&);
            void _mouseReleaseEventRipple(ui::MouseClickEvent&);
            void _mouseReleaseEventRoll(ui::MouseClickEvent&);
            void _mouseReleaseEventSlice(ui::MouseClickEvent&);
            void _mouseReleaseEventSlide(ui::MouseClickEvent&);
            void _mouseReleaseEventSlip(ui::MouseClickEvent&);
            void _mouseReleaseEventTrim(ui::MouseClickEvent&);

            bool _clampRangeToNeighborTransitions(const OTIO_NS::Item* item,
                                                  const OTIO_NS::TimeRange& proposedRange,
                                                  OTIO_NS::TimeRange& clampedRange);

            void _drawInOutPoints(const math::Box2i&, const ui::DrawEvent&);
            math::Size2i
            _getLabelMaxSize(const std::shared_ptr<image::FontSystem>&) const;
            void _getTimeTicks(
                const std::shared_ptr<image::FontSystem>&, double& seconds,
                int& tick);
            void _drawTimeTicks(const math::Box2i&, const ui::DrawEvent&);
            void _drawFrameMarkers(const math::Box2i&, const ui::DrawEvent&);
            void _drawTimeLabels(const math::Box2i&, const ui::DrawEvent&);
            void _drawCacheInfo(const math::Box2i&, const ui::DrawEvent&);
            void _drawCurrentTime(const math::Box2i&, const ui::DrawEvent&);
            void _getTransitionItems(std::vector<IBasicItem*>& items,
                                     const int trackNumber,
                                     const OTIO_NS::TimeRange& transitionRange);
            void _getTransitionTimeRanges(std::vector<otime::TimeRange>& items,
                                          const int trackNumber,
                                          const OTIO_NS::TimeRange& transitionRange);
            void _addOneFrameGap(const OTIO_NS::RationalTime& videoTime,
                                 OTIO_NS::TimeRange& timeRange);
            bool _transitionIntersects(const std::shared_ptr<IItem> transition,
                                       const int transitionTrack,
                                       const OTIO_NS::TimeRange& timeRange);
            void _tracksUpdate();
            void _textUpdate();

            TLRENDER_PRIVATE();
        };
    } // namespace timelineui
} // namespace tl
