// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#pragma once

#include <opentimelineio/transition.h>

#include <tlIO/IO.h>

namespace tl
{
    namespace timeline
    {
        struct TransitionOffsets
        {
            OTIO_NS::RationalTime in;
            OTIO_NS::RationalTime out;
        };

        //! Audio layer.
        struct AudioLayer
        {
            std::shared_ptr<audio::Audio> audio;

            OTIO_NS::TimeRange clipTimeRange;

            std::optional<TransitionOffsets> inTransition;
            std::optional<TransitionOffsets> outTransition;

            bool operator==(const AudioLayer&) const;
            bool operator!=(const AudioLayer&) const;
        };

        //! Audio data.
        struct AudioFrame
        {
            double seconds = -1.0;
            std::vector<AudioLayer> layers;

            bool operator==(const AudioFrame&) const;
            bool operator!=(const AudioFrame&) const;
        };

        //! Compare the time values of audio data.
        bool isTimeEqual(const AudioFrame&, const AudioFrame&);
    } // namespace timeline
} // namespace tl

#include <tlTimeline/AudioInline.h>
