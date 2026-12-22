// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.


#include "TimelineItem.h"
#include "TimelineItemPrivate.h"

#include <opentimelineio/gap.h>

namespace tl
{
    namespace timelineui
    {

        void TimelineItem::_mouseMoveEventRoll(ui::MouseMoveEvent& event)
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
                _mouse.pos.y = _mouse.pressPos.y;
                const int offset = _mouse.pos.x - _mouse.pressPos.x;

                struct Pending
                {
                    std::shared_ptr<Private::MouseItemData> item;
                    math::Box2i move;
                    int duration = 0;
                };
                std::vector<Pending> pending;
                bool valid = true;

                for (const auto& item : p.mouse.items)
                {
                    const math::Box2i& g = item->geometry;
                    OTIO_NS::TimeRange timeRange = item->p->getTimeRange();

                    const int transitionTrack = item->track;
                    std::vector<otime::TimeRange> itemRanges;
                    _getTransitionTimeRanges(itemRanges, transitionTrack,
                                             timeRange);

                    math::Size2i size = g.getSize();
                    math::Box2i move;
                    if (p.mouse.side == Private::MouseClick::Left)
                    {
                        size.w -= offset;
                        move = math::Box2i(g.min + _mouse.pos -
                                           _mouse.pressPos, size);
                    }
                    else
                    {
                        size.w += offset;
                        move = math::Box2i(g.min, size);
                    }

                    const OTIO_NS::RationalTime startTime = posToTime(move.x());
                    const OTIO_NS::RationalTime duration =
                        posToTime(move.x() + move.w()) - startTime;

                    timeRange = OTIO_NS::TimeRange(
                        startTime - _timeRange.start_time(), duration);
                    const OTIO_NS::RationalTime in_offset =
                        itemRanges[1].start_time() - timeRange.start_time();
                    const OTIO_NS::RationalTime out_offset =
                        timeRange.end_time_exclusive() -
                        itemRanges[1].start_time();

                    if (in_offset.value() <= 1.F || out_offset.value() <= 1.F ||
                        duration.value() <= 2.F ||
                        timeRange.start_time() <= itemRanges[0].start_time() ||
                        timeRange.start_time() >= itemRanges[0].end_time_exclusive() ||
                        timeRange.end_time_exclusive() >=
                        itemRanges[1].end_time_inclusive() ||
                        timeRange.end_time_exclusive() <=
                        itemRanges[0].end_time_inclusive() ||
                        _transitionIntersects(item->p, transitionTrack,
                                              timeRange))
                    {
                        valid = false;
                        break;
                    }

                    pending.push_back({item, move, int(duration.value())});
                }

                if (valid)
                {
                    for (const auto& pe : pending)
                    {
                        auto transitionItem =
                            static_cast<TransitionItem*>(pe.item->p.get());
                        transitionItem->setDurationLabel(std::to_string(pe.duration));
                        pe.item->p->setGeometry(pe.move);
                    }
                }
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
                    const OTIO_NS::TimeRange origTimeRange = timeRange;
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

                    OTIO_NS::RationalTime startTime = posToTime(move.x());
                    const OTIO_NS::RationalTime& duration  = posToTime(move.x() + move.w()) - startTime;


                    startTime -= _timeRange.start_time();
                    // Clamp on clips.
                    // Create new time range.
                    timeRange = OTIO_NS::TimeRange(startTime, duration);

                    // Clamp on available range if present.
                    const OTIO_NS::TimeRange orig = otioItem->trimmed_range();

                    const double videoRate = _timeRange.duration().rate();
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

        void TimelineItem::_mouseReleaseEventRoll(ui::MouseClickEvent& event)
        {
            TLRENDER_P();
            if (p.mouse.items.empty())
                return;
            switch (p.mouse.mode)
            {
            case Private::MouseMode::kNone:
                break;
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
                // NOTE: p.player is stale once the edit callback stores the
                //       undo (the viewer gets a duplicated timeline), so we
                //       must not edit its timeline.  We send the offsets to
                //       the callback, which stores the undo, edits the new
                //       timeline and saves it to the EDL0x****.otio file.
                //
                std::vector<timeline::MoveData> moves;
                for (const auto& item : p.mouse.items)
                {
                    const math::Box2i& g = item->geometry;
                    const OTIO_NS::TimeRange origRange = item->p->getTimeRange();
                    OTIO_NS::TimeRange timeRange = origRange;

                    math::Size2i size = g.getSize();
                    if (p.mouse.side == Private::MouseClick::Left)
                    {
                        size.w -= offset;
                        move = math::Box2i(
                            g.min + _mouse.pos - _mouse.pressPos, size);
                    }
                    else if (p.mouse.side == Private::MouseClick::Right)
                    {
                        size.w += offset;
                        move = math::Box2i(g.min, size);
                    }
                    else
                    {
                        continue;
                    }

                    OTIO_NS::RationalTime startTime = posToTime(move.x());
                    OTIO_NS::RationalTime duration =
                        posToTime(move.x() + move.w()) - startTime;

                    startTime -= _timeRange.start_time();
                    timeRange = OTIO_NS::TimeRange(startTime, duration);

                    const int trackIndex = item->track;
                    const int itemIndex = item->index;
                    const int otioItemIndex =
                        p.tracks[trackIndex].otioIndexes[itemIndex];
                    OTIO_NS::RationalTime startOffset =
                        timeRange.start_time() - origRange.start_time();
                    OTIO_NS::RationalTime durationOffset =
                        timeRange.duration() - origRange.duration();
                    // The clamp may reintroduce fractions: snap again.
                    const double videoRate = _timeRange.duration().rate();
                    startOffset    = roundToFrame(startOffset, videoRate);
                    durationOffset = roundToFrame(durationOffset, videoRate);

                    timeline::MoveData data;
                    data.type = (p.mouse.side == Private::MouseClick::Left)
                                    ? timeline::MoveType::RollLeft
                                    : timeline::MoveType::RollRight;
                    data.fromTrack = data.toTrack =
                        p.tracks[trackIndex].otioTrackIndex;
                    data.fromIndex = data.toIndex = itemIndex;
                    data.fromOtioIndex = data.toOtioIndex = otioItemIndex;
                    data.in_offset = startOffset;
                    data.out_offset = durationOffset;
                    moves.push_back(data);
                }
                if (!moves.empty() && p.moveCallback)
                    p.moveCallback(moves);
                break;
            }
            case Private::MouseMode::Transition:
            {
                _mouse.pos.y = _mouse.pressPos.y;
                const int offset = _mouse.pos.x - _mouse.pressPos.x;
                math::Box2i move;
                std::vector<timeline::MoveData> moveData;
                for (const auto& item : p.mouse.items)
                {
                    const math::Box2i& g = item->geometry;
                    OTIO_NS::TimeRange timeRange = item->p->getTimeRange();

                    // Get transition items (ie. the clips associated to the
                    // transition) time ranges.
                    const int transitionTrack = item->track;
                    const int transitionIndex = item->index;
                    std::vector<otime::TimeRange> itemRanges;
                    _getTransitionTimeRanges(itemRanges, transitionTrack,
                                             timeRange);

                    const OTIO_NS::RationalTime oneFrame =
                        OTIO_NS::RationalTime(1.F, timeRange.duration().rate());

                    if (p.mouse.side == Private::MouseClick::Left)
                    {
                        math::Size2i size = g.getSize();
                        size.w -= offset;

                        move = math::Box2i(
                            g.min + _mouse.pos - _mouse.pressPos,
                            size );

                    }
                    else if (p.mouse.side == Private::MouseClick::Right)
                    {
                        math::Size2i size = g.getSize();
                        size.w += offset;
                        move = math::Box2i(g.min, size);
                    }

                    OTIO_NS::RationalTime startTime = posToTime(move.x());
                    OTIO_NS::RationalTime duration  = posToTime(move.x() + move.w()) -
                                                    startTime;

                    startTime -= _timeRange.start_time();
                    timeRange = OTIO_NS::TimeRange(startTime, duration);

                    // Clamp on clips.
                    if (duration.value() <= 2.F)
                    {
                        duration  = OTIO_NS::RationalTime(2.F, duration.rate());
                        timeRange = OTIO_NS::TimeRange(startTime, duration);

                    }


                    if (timeRange.start_time() <= itemRanges[0].start_time())
                    {
                        auto diff = itemRanges[0].start_time() - timeRange.start_time()
                                    + oneFrame;
                        timeRange = OTIO_NS::TimeRange(itemRanges[0].start_time() + oneFrame,
                                                     timeRange.duration() - diff);
                    }

                    if (timeRange.start_time() >= itemRanges[0].end_time_exclusive())
                    {
                        timeRange = OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                            itemRanges[1].start_time() - oneFrame,
                            timeRange.end_time_inclusive());
                    }

                    if (timeRange.end_time_exclusive() >= itemRanges[1].end_time_inclusive())
                    {
                        timeRange = OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                            timeRange.start_time(),
                            itemRanges[1].end_time_inclusive());
                        timeRange = timeRange.duration_extended_by(-oneFrame);
                    }

                    if (timeRange.end_time_exclusive() <= itemRanges[0].end_time_inclusive())
                    {
                        timeRange = OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                            timeRange.start_time(),
                            itemRanges[0].end_time_inclusive());
                        timeRange = timeRange.duration_extended_by(oneFrame);
                    }

                    // Clamp on other transitions.
                    if (_transitionIntersects(item->p, transitionTrack, timeRange))
                    {
                        for (const auto& transition : p.tracks[transitionTrack].transitions)
                        {
                            if (item->p == transition)
                                continue;
                            const OTIO_NS::TimeRange transitionRange = transition->getTimeRange();
                            if (timeRange.start_time() <= transitionRange.end_time_exclusive())
                            {
                                auto diff = transitionRange.end_time_inclusive() - timeRange.start_time();
                                timeRange = OTIO_NS::TimeRange(timeRange.start_time() + diff + oneFrame,
                                                             timeRange.duration() - diff - oneFrame);

                            }
                            else if (timeRange.end_time_exclusive() >= transitionRange.start_time())
                            {
                                timeRange = OTIO_NS::TimeRange(transitionRange.start_time() - oneFrame,
                                                             timeRange.duration() + oneFrame);
                            }
                        }
                    }

                    const OTIO_NS::RationalTime in_offset = itemRanges[1].start_time() -
                                                          timeRange.start_time();
                    const OTIO_NS::RationalTime out_offset = timeRange.end_time_exclusive() -
                                                           itemRanges[1].start_time();
                    assert(timeRange.contains(itemRanges[1].start_time()));
                    assert(in_offset.value() >= 1.F);
                    assert(out_offset.value() >= 1.F);

                    const int transitionOtioIndex =
                        p.tracks[transitionTrack].otioTransitionIndexes[transitionIndex];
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
                auto otioTimeline = timeline::move(
                    p.player->getTimeline()->getTimeline().value, moveData);
                p.player->setTimeline(otioTimeline);
            }
            }
        }

    }
}
