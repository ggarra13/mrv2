// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.


#include "TimelineItem.h"
#include "TimelineItemPrivate.h"

namespace tl
{
    namespace timelineui
    {

        void TimelineItem::_mouseMoveEventSlip(ui::MouseMoveEvent& event)
        {
            TLRENDER_P();
            if (p.mouse.items.empty())
                return;
            switch (p.mouse.mode)
            {
            case Private::MouseMode::kNone:
                break;
            case Private::MouseMode::Transition:
                break;
            case Private::MouseMode::Item:
            {
                for (const auto& item : p.mouse.items)
                {
                    const math::Box2i& g = item->geometry;
                    auto clip = static_cast<IBasicItem*>(item->p.get());
                    OTIO_NS::TimeRange trimmedRange = clip->getTrimmedRange();
                    const OTIO_NS::Item* otioItem = clip->getOtioItem();
                    const auto* otioClip =
                        dynamic_cast<const OTIO_NS::Clip*>(otioItem);
                    if (!otioClip)
                        continue;

                    // Move the start and duration to clip time from timeline time.
                    OTIO_NS::RationalTime startTime = posToTime(event.prev.x);
                    const OTIO_NS::RationalTime endTime = posToTime(event.pos.x);
                    const OTIO_NS::RationalTime offset  = endTime - startTime;

                    startTime = trimmedRange.start_time() + offset;
                    auto duration = trimmedRange.duration();

                    // Clamp on available range if present.
                    OTIO_NS::ErrorStatus status;
                    const auto& availableRange = otioClip->available_range(&status);
                    if (!OTIO_NS::is_error(status))
                    {
                        if (startTime < availableRange.start_time())
                            startTime = availableRange.start_time();

                        if (duration > availableRange.duration())
                            duration = availableRange.duration();
                    }
                    else
                    {
                        if (startTime <
                            OTIO_NS::RationalTime(0, startTime.rate()))
                            startTime = OTIO_NS::RationalTime(0,
                                                            startTime.rate());
                        if (duration.value() <= 1.F)
                            duration = OTIO_NS::RationalTime(1.F,
                                                           duration.rate());
                    }

                    // Only the visual item is changed while dragging.  The
                    // otio timeline is edited on release, by the callback,
                    // on the timeline that is saved to the EDL.
                    const OTIO_NS::RationalTime origStart =
                        otioItem->trimmed_range().start_time();
                    const OTIO_NS::TimeRange newTimeRange(startTime, duration);
                    clip->setTrimmedRange(newTimeRange);
                    clip->setSlipPreview(newTimeRange.start_time() - origStart);
                }
                break;
            }
            default:
                break;
            }
        }

        void TimelineItem::_mouseReleaseEventSlip(ui::MouseClickEvent& event)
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
                break;
            }
            case Private::MouseMode::Item:
            {
                // The undo was already stored on mouse press.  The otio item
                // was not touched while dragging, so its range is the
                // original one and the visual item holds the slipped one.
                std::vector<timeline::MoveData> moves;
                for (const auto& item : p.mouse.items)
                {
                    auto clip = static_cast<IBasicItem*>(item->p.get());
                    const OTIO_NS::Item* otioItem = clip->getOtioItem();
                    if (!dynamic_cast<const OTIO_NS::Clip*>(otioItem))
                        continue;

                    const OTIO_NS::TimeRange origRange =
                        otioItem->trimmed_range();
                    const OTIO_NS::TimeRange newRange = clip->getTrimmedRange();
                    const OTIO_NS::RationalTime startOffset =
                        newRange.start_time() - origRange.start_time();
                    if (startOffset.value() == 0.0)
                        continue;

                    clip->setSlipPreview(time::invalidTime);

                    const int trackIndex = item->track;
                    const int itemIndex = item->index;

                    timeline::MoveData data;
                    data.type = timeline::MoveType::Trim; // slip = trim with
                                                          // no duration change
                    data.fromTrack = data.toTrack =
                        p.tracks[trackIndex].otioTrackIndex;
                    data.fromIndex = data.toIndex = itemIndex;
                    data.fromOtioIndex = data.toOtioIndex =
                        p.tracks[trackIndex].otioIndexes[itemIndex];
                    data.in_offset = startOffset;
                    data.out_offset =
                        OTIO_NS::RationalTime(0.0, origRange.duration().rate());
                    moves.push_back(data);
                }
                if (!moves.empty() && p.moveCallback)
                    p.moveCallback(moves);
                break;
            }
            default:
                break;
            }
        }

    }
}
