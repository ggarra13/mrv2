// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// Copyright (c) 2024-Present Gonzalo Garramuño
// All rights reserved.

#pragma once

#include "Namespace.h"
#include "ThumbnailSystem.h"
#include "TimelineItem.h"
#include "EffectItem.h"
#include "TransitionItem.h"

#include <tlUI/Label.h>

namespace tl
{
    namespace timelineui
    {
        struct TimelineItem::Private
        {
            std::shared_ptr<timeline::Player> player;
            OTIO_NS::RationalTime currentTime = time::invalidTime;
            OTIO_NS::TimeRange inOutRange = time::invalidTimeRange;
            timeline::PlayerCacheInfo cacheInfo;
            bool editable = false;
            timeline::EditMode editMode = timeline::EditMode::Move;
            bool stopOnScrub = true;
            std::function<void(const std::vector<timeline::MoveData>&)>
            moveCallback;
            std::shared_ptr<observer::Value<bool> > scrub;
            std::shared_ptr<observer::Value<otime::RationalTime> > timeScrub;
            std::vector<int> frameMarkers;
            int minimumHeight = 0;
            bool rulerSpace = true;
            std::shared_ptr<ThumbnailSystem> thumbnailSystem;
            std::unordered_map<std::string,
                               std::vector<std::shared_ptr<image::Glyph>> > labelsCache;
            struct Track
            {
                int index = 0;
                //! Index in the OTIO stack (disabled tracks are counted).
                int otioTrackIndex = 0;
                TrackType type = TrackType::kNone;
                OTIO_NS::TimeRange timeRange;
                std::shared_ptr<ui::Label> label;
                std::shared_ptr<ui::Label> durationLabel;

                std::vector<std::shared_ptr<IItem> > items;
                std::vector<int> otioIndexes;

                std::map<int, std::vector<std::shared_ptr<EffectItem> > > effects;


                std::vector<std::shared_ptr<TransitionItem> > transitions;
                std::vector<int> otioTransitionIndexes;

                math::Size2i size;
                int clipHeight = 0;
                int transitionHeight = 0;
                //! Row occupied by the clips (empty if the track is hidden).
                math::Box2i clipArea;
            };
            std::vector<Track> tracks;
            //! Track indexes from the top of the display to the bottom.
            std::vector<int> displayOrder;

            struct SizeData
            {
                bool sizeInit = true;
                int margin = 0;
                int border = 0;
                int handle = 0;
                image::FontInfo fontInfo = image::FontInfo("", 0);
                image::FontMetrics fontMetrics;

                math::Vector2i scrollPos;
                std::vector<timeline::TextInfo> textInfos;
            };
            SizeData size;

            struct DrawData
            {
                std::vector<math::Box2i> dropTargets;
            };
            DrawData draw;

            enum class MouseMode
            {
                kNone,
                CurrentTime,
                Item,
                Transition
            };

            enum class MouseClick
            {
                Center,
                Left,
                Right,
            };

            struct MouseItemData
            {
                MouseItemData();
                MouseItemData(
                    const std::shared_ptr<IItem>&, int index, int track);

                ~MouseItemData();

                std::shared_ptr<IItem> p;
                int index = -1;
                int track = -1;
                math::Box2i geometry;
            };
            struct MouseItemDropTarget
            {
                int index = -1;
                int track = -1;
                math::Box2i mouse;
                math::Box2i draw;
            };
            struct MouseData
            {
                MouseMode mode = MouseMode::kNone;
                std::vector<std::shared_ptr<MouseItemData> > items;
                std::vector<MouseItemDropTarget> dropTargets;
                int currentDropTarget = -1;
                MouseClick side = MouseClick::Center;
            };
            MouseData mouse;

            std::shared_ptr<observer::ValueObserver<otime::RationalTime> >
                currentTimeObserver;
            std::shared_ptr<observer::ValueObserver<otime::TimeRange> >
                inOutRangeObserver;
            std::shared_ptr<observer::ValueObserver<timeline::PlayerCacheInfo> >
                cacheInfoObserver;

            struct Associated
            {
                std::shared_ptr<IItem> item;
                int index = 0;
                int track = 0;
            };

            std::vector<Associated> getAssociated(
                const std::shared_ptr<IItem>& item, int trackIndex,
                bool transitions = false) const;

            std::vector<MouseItemDropTarget>
            getDropTargets(int index, int track);
        };
    } // namespace timelineui
} // namespace tl
