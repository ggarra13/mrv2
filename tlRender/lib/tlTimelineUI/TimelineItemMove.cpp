// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.


#include "TimelineItem.h"
#include "TimelineItemPrivate.h"

#include <set>

namespace tl
{
    namespace timelineui
    {
        namespace
        {
            //! Clamp a transition start (relative time) so it keeps at least one
            //! frame over each neighboring clip and stays inside both.
            //! "oneFrame" must be the same for every track (the timeline
            //! frame, NOT the item's own rate: audio items run at the sample
            //! rate, where "one frame" would be one sample and the clamped
            //! audio transition would no longer line up with the video one).
            //! Returns false if no valid position exists.
            bool clampTransitionStart(
                const OTIO_NS::TimeRange& left, const OTIO_NS::TimeRange& right,
                const OTIO_NS::RationalTime& duration,
                const OTIO_NS::RationalTime& oneFrame,
                OTIO_NS::RationalTime& start)
            {
                const OTIO_NS::RationalTime cut = right.start_time();
                const OTIO_NS::RationalTime minStart =
                    std::max(left.start_time(), cut + oneFrame - duration);
                // Last frame of the left clip (end_time_inclusive() would be
                // rate dependent).
                const OTIO_NS::RationalTime maxStart = std::min(
                    left.end_time_exclusive() - oneFrame,
                    right.end_time_exclusive() - duration);
                if (maxStart < minStart)
                    return false;
                start = std::min(std::max(start, minStart), maxStart);
                return true;
            }
        }

        void TimelineItem::_mouseReleaseEventMove(ui::MouseClickEvent& event)
        {
            TLRENDER_P();
            if (!p.mouse.items.empty() && p.mouse.currentDropTarget != -1)
            {
                const auto& dropTarget =
                    p.mouse.dropTargets[p.mouse.currentDropTarget];
                const int tracksSize = static_cast<int>(p.tracks.size());

                // Time in the timeline where the dragged item is dropped: the
                // start of the item it is dropped in front of, or the end of
                // the last item when dropped at the end of the track.  The
                // associated items (like the audio of a video clip) live in
                // other tracks, whose items do not necessarily have the same
                // indexes (gaps, different clip splits), so they are placed
                // by time instead of by index.
                // An empty track is dropped onto at time zero.
                OTIO_NS::RationalTime dropTime(0.0, 24.0);
                if (dropTarget.track >= 0 && dropTarget.track < tracksSize)
                {
                    const auto& items = p.tracks[dropTarget.track].items;
                    if (dropTarget.index >= 0 &&
                        dropTarget.index < static_cast<int>(items.size()))
                    {
                        dropTime =
                            items[dropTarget.index]->getTimeRange().start_time();
                    }
                    else if (!items.empty())
                    {
                        dropTime =
                            items.back()->getTimeRange().end_time_exclusive();
                    }
                }

                // Index of the first item in the track starting at or after
                // the drop time (the item count if there is none).
                auto findDropIndex = [&](int track)
                {
                    const auto& items = p.tracks[track].items;
                    const double rate =
                        dropTime.rate() > 0.0 ? dropTime.rate() : 24.0;
                    const double tolerance = 0.5 / rate;
                    const double time = dropTime.to_seconds();
                    for (int i = 0; i < static_cast<int>(items.size()); ++i)
                    {
                        if (!items[i])
                            continue;
                        const double start =
                            items[i]->getTimeRange().start_time().to_seconds();
                        if (start >= time - tolerance)
                            return i;
                    }
                    return static_cast<int>(items.size());
                };

                // Position of a track among the tracks of its kind.
                auto kindPosition = [&](int track)
                {
                    int out = 0;
                    for (int i = 0; i < track; ++i)
                    {
                        if (p.tracks[i].type == p.tracks[track].type)
                            ++out;
                    }
                    return out;
                };

                // Track of the same kind "offset" places away, or -1.
                auto offsetTrack = [&](int track, int offset)
                {
                    const int position = kindPosition(track) + offset;
                    for (int i = 0; i < tracksSize; ++i)
                    {
                        if (p.tracks[i].type == p.tracks[track].type &&
                            kindPosition(i) == position)
                            return i;
                    }
                    return -1;
                };

                // How many tracks the clicked item moved, say V1 to V2.
                // Linked items move the same amount (A1 to A2).
                const int primaryTrack = p.mouse.items[0]->track;
                const int offset = kindPosition(dropTarget.track) -
                                   kindPosition(primaryTrack);

                // If any linked item of a kind has no track to go to, all
                // of that kind stay put, so they do not pile onto one track.
                std::set<TrackType> blocked;
                for (const auto& item : p.mouse.items)
                {
                    if (offsetTrack(item->track, offset) < 0)
                        blocked.insert(p.tracks[item->track].type);
                }

                std::vector<timeline::MoveData> moveData;
                for (const auto& item : p.mouse.items)
                {
                    const int fromTrack = item->track;
                    const int fromIndex = item->index;
                    const int toTrack =
                        blocked.count(p.tracks[fromTrack].type)
                            ? fromTrack
                            : offsetTrack(fromTrack, offset);
                    if (fromTrack < 0 || fromTrack >= tracksSize ||
                        toTrack < 0 || toTrack >= tracksSize)
                        continue;

                    const auto& fromOtioIndexes =
                        p.tracks[fromTrack].otioIndexes;
                    if (fromIndex < 0 ||
                        fromIndex >= static_cast<int>(fromOtioIndexes.size()))
                        continue;
                    const int fromOtioIndex = fromOtioIndexes[fromIndex];

                    // The clicked item uses the drop target index as is.
                    int toIndex = dropTarget.index;
                    if (toTrack != dropTarget.track)
                        toIndex = findDropIndex(toTrack);

                    const auto& toOtioIndexes = p.tracks[toTrack].otioIndexes;
                    int toOtioIndex;
                    if (toIndex >= 0 &&
                        toIndex < static_cast<int>(toOtioIndexes.size()))
                    {
                        toOtioIndex = toOtioIndexes[toIndex];
                    }
                    else
                    {
                        // Dropped past the last item: the otio index must be
                        // past the last item's otio index (transitions
                        // included), not just the item count.
                        toOtioIndex =
                            toOtioIndexes.empty() ? 0 : toOtioIndexes.back() + 1;
                    }
                    moveData.push_back(
                        {
                            timeline::MoveType::Clip,
                            p.tracks[fromTrack].otioTrackIndex, fromIndex,
                            fromOtioIndex,
                            p.tracks[toTrack].otioTrackIndex, toIndex,
                            toOtioIndex
                        });
                    item->p->hide();
                }
                if (p.moveCallback)
                    p.moveCallback(moveData);
            }
            else if (!p.mouse.items.empty() &&
                     p.mouse.mode == Private::MouseMode::Transition)
            {
                std::vector<timeline::MoveData> moveData;
                for (const auto& item : p.mouse.items)
                {
                    const math::Box2i& g = item->geometry;
                    const std::shared_ptr<IItem> transition = item->p;
                    const int transitionIndex = item->index;
                    const int transitionTrack = item->track;

                    math::Box2i move(
                        g.min + _mouse.pos - _mouse.pressPos, g.getSize());

                    // Still the original range: setTimeRange has not been called yet.
                    OTIO_NS::TimeRange timeRange = transition->getTimeRange();
                    const OTIO_NS::RationalTime duration = timeRange.duration();
                    const double frameRate = _data->speed;
                    const OTIO_NS::RationalTime oneFrame(1.0, frameRate);

                    std::vector<otime::TimeRange> itemRanges;
                    _getTransitionTimeRanges(itemRanges, transitionTrack, timeRange);
                    const OTIO_NS::TimeRange& left  = itemRanges[0];
                    const OTIO_NS::TimeRange& right = itemRanges[1];

                    // The pixel position was truncated, so clamp again.
                    OTIO_NS::RationalTime startTime = roundToFrame(
                        posToTime(transition->getGeometry().x()) -
                        _timeRange.start_time(),
                        frameRate);
                    if (!clampTransitionStart(
                            left, right, duration, oneFrame, startTime))
                        continue;

                    timeRange = OTIO_NS::TimeRange(startTime, duration);
                    const math::Size2i& sizeHint = transition->getSizeHint();
                    transition->setTimeRange(timeRange);
                    const int y = item->geometry.y();
                    transition->setGeometry(math::Box2i(
                                                _geometry.min.x +
                                                timeRange.start_time().rescaled_to(1.0).value() * _scale,
                                                y, sizeHint.w, sizeHint.h));

                    const int transitionOtioIndex =
                        p.tracks[transitionTrack].otioTransitionIndexes[transitionIndex];
                    const OTIO_NS::RationalTime in_offset =
                        right.start_time() - timeRange.start_time();
                    const OTIO_NS::RationalTime out_offset =
                        timeRange.end_time_exclusive() - right.start_time();
                    const int otioTrack =
                        p.tracks[transitionTrack].otioTrackIndex;
                    moveData.push_back(
                        {
                            timeline::MoveType::Transition,
                            otioTrack, transitionIndex, transitionOtioIndex,
                            otioTrack, transitionIndex, transitionOtioIndex,
                            in_offset, out_offset
                        });
                }
                if (p.moveCallback)
                    p.moveCallback(moveData);
            }
            if (!p.mouse.dropTargets.empty())
            {
                p.mouse.dropTargets.clear();
                _updates |= ui::Update::Draw;
            }
            p.mouse.currentDropTarget = -1;
        }

        void TimelineItem::_mouseMoveEventMove(ui::MouseMoveEvent& event)
        {
            TLRENDER_P();

            switch (p.mouse.mode)
            {
            case Private::MouseMode::kNone:
                break;
            case Private::MouseMode::CurrentTime:
            {
                const OTIO_NS::RationalTime time = posToTime(event.pos.x);
                p.timeScrub->setIfChanged(time);
                p.player->seek(time);
                break;
            }
            case Private::MouseMode::Transition:
            {
                if (!p.mouse.items.empty())
                {
                    _mouse.pos.y = _mouse.pressPos.y;

                    for (const auto& item : p.mouse.items)
                    {
                        const math::Box2i& g = item->geometry;
                        auto transitionItem =
                            dynamic_cast<TransitionItem*>(item->p.get());
                        if (!transitionItem)
                            continue;

                        math::Box2i move(
                            g.min + _mouse.pos - _mouse.pressPos, g.getSize());

                        OTIO_NS::TimeRange timeRange = transitionItem->getTimeRange();
                        const OTIO_NS::RationalTime duration = timeRange.duration();
                        const double rate = _data->speed;
                        const OTIO_NS::RationalTime oneFrame(1.0, rate);

                        const int transitionTrack = item->track;
                        std::vector<otime::TimeRange> itemRanges;
                        _getTransitionTimeRanges(itemRanges, transitionTrack, timeRange);

                        const OTIO_NS::TimeRange& left  = itemRanges[0];
                        const OTIO_NS::TimeRange& right = itemRanges[1];
                        const OTIO_NS::RationalTime cut = right.start_time();

                        // Valid range for the transition start (relative times):
                        //  - at least one frame over the right clip
                        //  - at least one frame over the left clip
                        //  - inside both clips
                        OTIO_NS::RationalTime startTime = roundToFrame(
                            posToTime(move.x()) - _timeRange.start_time(), rate);
                        if (!clampTransitionStart(
                                left, right, duration, oneFrame, startTime))
                            continue;
                        timeRange = OTIO_NS::TimeRange(startTime, duration);

                        // Clamp on other transitions (relative time, like the stored ones).
                        if (_transitionIntersects(item->p, transitionTrack, timeRange))
                            continue;

                        const int x = _geometry.min.x +
                                      startTime.rescaled_to(1.0).value() * _scale;
                        item->p->setGeometry(
                            math::Box2i(x, move.y(), g.w(), g.h()));
                    }
                }
                break;
            }
            case Private::MouseMode::Item:
            {
                if (!p.mouse.items.empty())
                {
                    for (const auto& item : p.mouse.items)
                    {
                        const math::Box2i& g = item->geometry;
                        item->p->setGeometry(math::Box2i(
                            g.min + _mouse.pos - _mouse.pressPos, g.getSize()));
                    }

                    int dropTarget = -1;
                    for (size_t i = 0; i < p.mouse.dropTargets.size(); ++i)
                    {
                        if (math::contains(p.mouse.dropTargets[i].mouse,
                                           event.pos))
                        {
                            dropTarget = i;
                            break;
                        }
                    }
                    if (dropTarget != p.mouse.currentDropTarget)
                    {
                        for (const auto& item : p.mouse.items)
                        {
                            item->p->setSelectRole(
                                dropTarget != -1 ? ui::ColorRole::Green
                                                 : ui::ColorRole::Checked);
                        }
                        p.mouse.currentDropTarget = dropTarget;
                        _updates |= ui::Update::Draw;
                    }
                }
                break;
            }
            default:
                break;
            }
        }
    }
}
