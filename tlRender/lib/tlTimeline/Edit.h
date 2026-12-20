// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#pragma once

#include <tlCore/Time.h>

#include <nlohmann/json.hpp>

#include <opentimelineio/clip.h>
#include <opentimelineio/timeline.h>

namespace tl
{
    namespace timeline
    {
        //! Copy the given timeline.
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>
        copy(const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&);

        //! Edit Modes supported.
        //! \@see: https://github.com/mccartnm/OpenTimelineIO/blob/openedit_design/docs/design/editorial_design.md
        enum class EditMode
        {
            kNone,
            Fill,
            Insert,
            Move,
            Overwrite,
            Ripple,
            Roll,
            Select,
            Slice,
            Slip,
            Slide,
            Trim,

            Count,
            First = Move
        };
        TLRENDER_ENUM(EditMode);
        TLRENDER_ENUM_SERIALIZE(EditMode);

        enum class MoveType
        {
            UndoOnly,
            Clip,
            Transition,
            Trim,
            RollLeft,
            RollRight,

            Count,
            First = UndoOnly
        };
        TLRENDER_ENUM(MoveType);
        TLRENDER_ENUM_SERIALIZE(MoveType);

        //! Move items data.
        struct MoveData
        {
            MoveType type = MoveType::Clip;

            // Clip move variables.
            int fromTrack = 0;
            int fromIndex = 0;
            int fromOtioIndex = 0;
            int toTrack = 0;
            int toIndex = 0;
            int toOtioIndex = 0;

            // Transition move variables.
            OTIO_NS::RationalTime in_offset = time::invalidTime;
            OTIO_NS::RationalTime out_offset = time::invalidTime;

            bool operator==(const MoveData&) const = default;
        };

        void to_json(nlohmann::json&, const MoveData&);

        void from_json(const nlohmann::json&, MoveData&);

        //! Move items in the timeline.
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> move(
            const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&,
            const std::vector<MoveData>&);
    } // namespace timeline
} // namespace tl
