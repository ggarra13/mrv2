// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.


#include "TimelineItem.h"
#include "TimelineItemPrivate.h"

namespace tl
{
    namespace timelineui
    {

        void TimelineItem::_mouseMoveEventTrim(ui::MouseMoveEvent& event)
        {
            TLRENDER_P();
            if (p.mouse.items.empty())
                return;
            switch (p.mouse.mode)
            {
            case Private::MouseMode::kNone:
                break;
            case Private::MouseMode::Transition:
            {
                _mouseMoveEventRoll(event);
                break;
            }
            case Private::MouseMode::Item:
            {
                _mouse.pos.y = _mouse.pressPos.y;
                const int offset = _mouse.pos.x - _mouse.pressPos.x;
                math::Box2i move;
                bool changed = false;

                for (const auto& item : p.mouse.items)
                {
                    const math::Box2i& g = item->geometry;
                    auto clip = static_cast<IBasicItem*>(item->p.get());
                    OTIO_NS::TimeRange timeRange = clip->getTimeRange();
                    const OTIO_NS::Item* otioItem = clip->getOtioItem();

                    if (p.mouse.side == Private::MouseClick::Left)
                    {
                        math::Size2i size = g.getSize();
                        size.w -= offset;

                        move = math::Box2i(
                            g.min + _mouse.pos - _mouse.pressPos,
                            size );
                    }
                    else
                    {
                        math::Size2i size = g.getSize();
                        size.w += offset;
                        move = math::Box2i(g.min, size);
                    }


                    const double videoRate = _timeRange.duration().rate();
                    OTIO_NS::RationalTime startTime = posToTime(move.x());
                    OTIO_NS::RationalTime duration  = posToTime(move.x() + move.w()) - startTime;
                    startTime -= _timeRange.start_time();

                    // Clamp on clips.
                    const OTIO_NS::TimeRange orig = otioItem->trimmed_range();

                    const auto startDelta =
                        roundToFrame(startTime - timeRange.start_time(), videoRate);
                    const auto durDelta =
                        roundToFrame(duration - timeRange.duration(), videoRate);

                    const OTIO_NS::TimeRange proposedTrimmed(
                        orig.start_time() + startDelta,
                        orig.duration() + durDelta);

                    OTIO_NS::ErrorStatus status;
                    const auto availableRange = otioItem->available_range(&status);
                    if (!OTIO_NS::is_error(status))
                    {
                        const double rate = availableRange.duration().rate();
                        const auto propStart = proposedTrimmed.start_time().rescaled_to(rate);
                        const auto propEnd   = proposedTrimmed.end_time_exclusive().rescaled_to(rate);
                        const auto availStart = availableRange.start_time();
                        const auto availEnd   = availableRange.end_time_exclusive();

                        if (propStart < availStart || propEnd > availEnd)
                            continue; // or clamp move/proposedTrimmed to [availStart, availEnd]
                    }

                    // Live feedback: show the new in/out frames of the clip
                    // while dragging (the otio item is only edited on release).
                    {
                        clip->setTrimmedRange(proposedTrimmed);
                        clip->setDurationPreview(timeRange.duration() + durDelta);
                    }
                    item->p->setGeometry(move);
                    changed = true;
                }

                // Items being dragged are skipped by the layout, so ask
                // for a layout and draw to show the shrinking / expanding.
                if (changed)
                {
                    _updates |= ui::Update::Size;
                    _updates |= ui::Update::Draw;
                }
                break;
            }
            default:
                break;
            }
        }

        void TimelineItem::_mouseReleaseEventTrim(ui::MouseClickEvent& event)
        {
            TLRENDER_P();
            if (p.mouse.items.empty())
                return;
            switch (p.mouse.mode)
            {
            case Private::MouseMode::CurrentTime:
            {
                break;
            }
            case Private::MouseMode::Item:
            {
                _mouse.pos.y = _mouse.pressPos.y;
                const int offset = _mouse.pos.x - _mouse.pressPos.x;
                math::Box2i move;

                //
                // NOTE: p.player belongs to the item and is stale once
                //       the edit callback stores the undo (the viewer gets
                //       a duplicated timeline).  So here we only READ the
                //       timeline to compute the offsets.  The actual edit
                //       is applied by the callback on the new timeline,
                //       which is then saved to the EDL0x****.otio file.
                //
                const auto otioTimeline = p.player->getTimeline()->getTimeline();
                std::vector<timeline::MoveData> moves;
                for (const auto& item : p.mouse.items)
                {
                    const math::Box2i& g = item->geometry;
                    OTIO_NS::TimeRange timeRange = item->p->getTimeRange();
                    const OTIO_NS::TimeRange origRange = timeRange;

                    math::Size2i size = g.getSize();
                    if (p.mouse.side == Private::MouseClick::Left)
                    {
                        size.w -= offset;
                        move = math::Box2i(
                            g.min + _mouse.pos - _mouse.pressPos, size);
                    }
                    else
                    {
                        size.w += offset;
                        move = math::Box2i(g.min, size);
                    }

                    const double videoRate = _timeRange.duration().rate();
                    OTIO_NS::RationalTime startTime = posToTime(move.x());
                    OTIO_NS::RationalTime duration =
                        posToTime(move.x() + move.w()) - startTime;

                    startTime -= _timeRange.start_time();
                    timeRange = OTIO_NS::TimeRange(startTime, duration);

                    auto startOffset =
                        timeRange.start_time() - origRange.start_time();
                    auto durationOffset =
                        timeRange.duration() - origRange.duration();

                    startOffset    = roundToFrame(startOffset, videoRate);
                    durationOffset = roundToFrame(durationOffset, videoRate);

                    const int trackIndex = item->track;
                    const int itemIndex = item->index;
                    const int otioItemIndex =
                        p.tracks[trackIndex].otioIndexes[itemIndex];

                    const auto& child =
                        otioTimeline->tracks()->children()[
                            p.tracks[trackIndex].otioTrackIndex];
                    auto otioTrack =
                        OTIO_NS::dynamic_retainer_cast<OTIO_NS::Track>(child);
                    if (!otioTrack)
                        continue;
                    auto otioItem = OTIO_NS::dynamic_retainer_cast<OTIO_NS::Item>(
                        otioTrack->children()[otioItemIndex]);
                    if (!otioItem)
                        continue;

                    auto parentRange = otioItem->trimmed_range_in_parent().value();
                    auto proposedRange = OTIO_NS::TimeRange(
                        parentRange.start_time() + startOffset,
                        parentRange.duration() + durationOffset);
                    OTIO_NS::TimeRange clampedRange;
                    _clampRangeToNeighborTransitions(
                        otioItem, proposedRange, clampedRange);

                    // Apply the correction done by the clamp.
                    startOffset +=
                        clampedRange.start_time() - proposedRange.start_time();
                    durationOffset +=
                        clampedRange.duration() - proposedRange.duration();

                    // The clamp may reintroduce fractions: snap again.
                    startOffset    = roundToFrame(startOffset, videoRate);
                    durationOffset = roundToFrame(durationOffset, videoRate);

                    timeline::MoveData data;
                    data.type = timeline::MoveType::Trim;
                    data.fromTrack = data.toTrack =
                        p.tracks[trackIndex].otioTrackIndex;
                    data.fromIndex = data.toIndex = itemIndex;
                    data.fromOtioIndex = data.toOtioIndex = otioItemIndex;
                    // Trim reuses the transition offsets:
                    // in_offset = start offset, out_offset = duration offset.
                    data.in_offset = startOffset;
                    data.out_offset = durationOffset;
                    moves.push_back(data);
                }

                // The callback stores the undo (once), applies the trim to
                // the new timeline and saves it to the EDL.
                if (!moves.empty() && p.moveCallback)
                    p.moveCallback(moves);
                break;
            }
            case Private::MouseMode::Transition:
            {
                _mouseReleaseEventRoll(event);
                break;
            }
            default:
                break;
            }
        }

    }
}
