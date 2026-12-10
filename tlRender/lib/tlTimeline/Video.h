// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#pragma once

#include <tlTimeline/ImageOptions.h>
#include <tlTimeline/Transition.h>

#include <tlCore/Box.h>
#include <tlCore/Image.h>
#include <tlCore/Time.h>

#include <optional>

namespace tl
{
    namespace timeline
    {
        //! Video layer.
        struct VideoLayer
        {
            std::shared_ptr<image::Image> image;
            std::shared_ptr<void> gpuFrame;
            ImageOptions imageOptions;

            std::shared_ptr<image::Image> imageB;
            std::shared_ptr<void> gpuFrameB;
            ImageOptions imageOptionsB;


            //! The box the image occupies within the timeline canvas, when the
            //! clip provides OTIO spatial coordinates (see the
            //! "available_image_bounds" media reference property). Clips that
            //! share the same box are displayed at the same size and position
            //! regardless of their image resolution.
            //!
            //! This has been converted from the OTIO coordinate system: scaled
            //! from unit-less coordinates to pixels, flipped from Y-up
            //! Y-down, and translated so the canvas starts at the origin.
            std::optional<math::Box2f>   bounds;

            //! The canvas box for "imageB", which comes from the neighbouring
            //! clip during a transition and may be placed differently.
            std::optional<math::Box2f>   boundsB;

            Transition transition = Transition::kNone;
            float transitionValue = 0.F;

            //! Whether the image stands in for a frame the media does not have,
            //! rather than being the frame that was asked for. Carried per
            std::string                 path;

            //! The path of the media "imageB" came from.
            std::string                 pathB;

            //! Per layer overrides of the OCIO input color space; empty uses
            //! the item's. Filled by a consumer that resolves them from the
            //! paths and the image tags; the timeline itself says nothing
            //! about color.
            std::string                 ocioInput;
            std::string                 ocioInputB;

            //! Whether the image stands in for a frame the media does not have,
            //! rather than being the frame that was asked for. Carried per
            //! layer so that a comparison can say which of its sources it is
            //! about.
            bool                        missing         = false;

            //! The frame repeated in place of it, when there was one to repeat.
            std::optional<int64_t>      heldFrom;

            //! Whether the reader skipped this layer to keep up with a
            //! moving playhead, rather than decoding it (see
            //! io::IVideoRead::setPlayhead()). A declined layer carries no
            //! image and should not be cached or displayed as the answer
            //! for its time; the time should be asked for again later.
            bool                        declined        = false;

            bool operator == (const VideoLayer&) const = default;
        };

        //! Video data.
        struct VideoFrame
        {
            image::Size size;

            //! The size of the canvas shared by the whole timeline, when any
            //! clip provides OTIO spatial coordinates. The layer boxes are
            //! positioned within it. Empty otherwise, which lays the frame
            //! out from the image sizes instead.
            math::Size2i canvasSize;

            OTIO_NS::RationalTime time = time::invalidTime;
            std::vector<VideoLayer> layers;

            bool operator==(const VideoFrame&) const;
            bool operator!=(const VideoFrame&) const;
        };

        //! Compare the time values of video data.
        bool isTimeEqual(const VideoFrame&, const VideoFrame&);
    } // namespace timeline
} // namespace tl

#include <tlTimeline/VideoInline.h>
