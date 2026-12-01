// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#pragma once

#include <tlCore/Audio.h>
#include <tlCore/Image.h>
#include <tlCore/Time.h>

#include <optional>

namespace tl
{
    //! Audio and video I/O.
    namespace io
    {
        //! File types.
        enum class FileType {
            Unknown = 0,
            Movie = 1,
            Sequence = 2,
            Audio = 4,

            Count,
            First = Unknown
        };

        //! The video format of the file itself, which is not always the format
        //! it is decoded to: a ProRes file is read as YUV 4:2:2 10 bit and
        //! handed over as something the renderer can take. Empty for the
        //! formats that have nothing to say beyond the decoded information.
        struct VideoSourceInfo
        {
            std::string codec;
            std::string pixelFormat;

            bool operator == (const VideoSourceInfo&) const = default;
        };

        //! The audio format of the file itself, which is not always the
        //! format it is decoded to.
        struct AudioSourceInfo
        {
            std::string codec;
            audio::DataType type = audio::DataType::kNone;
            size_t channelCount = 0;
            size_t sampleRate = 0;

            bool operator == (const AudioSourceInfo&) const = default;
        };

        //! I/O information.
        struct Info
        {
            //! Video layer information.
            std::vector<image::Info> video;

            //! The video format of the file, as opposed to the decoded one
            //! above.
            VideoSourceInfo videoSource;

            //! Video time range.
            std::optional<OTIO_NS::TimeRange> videoTime;

            //! Audio information.
            audio::Info audio;

            //! The audio format of the file, as opposed to the decoded one
            //! above.
            AudioSourceInfo audioSource;

            //! Audio time range.
            std::optional<OTIO_NS::TimeRange> audioTime;

            //! Metadata tags.
            image::Tags tags;

            bool operator==(const Info&) const;
            bool operator!=(const Info&) const;
        };

        //! Add the tags describing the video, which are derived from the rest
        //! of the information rather than read from the file.
        void addVideoTags(io::Info&);

        //! Add the OTIO tags.
        void addOtioTags(
            image::Tags& tags, const std::string& clipName,
            const OTIO_NS::RationalTime& time);

        //! Merge the video half of the information with the audio half. Video
        //! and audio come from separate readers; this is how the two halves are
        //! put back together.
        io::Info merge(const io::Info& video, const io::Info& audio);

        //! Video I/O data.
        struct VideoData
        {
            VideoData();
            VideoData(
                const OTIO_NS::RationalTime&, uint16_t layer,
                const std::shared_ptr<image::Image>&);

            OTIO_NS::RationalTime time = time::invalidTime;
            uint16_t layer = 0;
            std::shared_ptr<image::Image> image;

            //! Whether the image stands in for a frame the media does not have,
            //! rather than being the frame that was asked for. Reported
            //! whatever the policy, so that showing it is a display choice and
            //! costs no reading.
            bool                        missing = false;

            //! The frame repeated in place of it, when there was one to repeat.
            //! it, the playhead having passed the frame while playing (see
            //! IVideoRead::setPlayhead()). The image is empty; the frame is not
            //! what the file holds there, and is not to be kept as such.
            bool                        declined = false;

            //! The frame repeated in place of it, when there was one to repeat.
            std::optional<int64_t>      heldFrom;

            //! A frame that lives on the GPU rather than in `image`, held
            //! type-erased so tlIO needs no GPU dependency. The reader that
            //! sets it and the renderer that reads it agree on the type (see
            //! webcodecs::getTexture()).
            //! When set, `image` is a 1x1 stand-in. Its lifetime is the
            //! frame's.
            std::shared_ptr<void> gpuFrame;

            bool operator==(const VideoData&) const;
            bool operator!=(const VideoData&) const;
            bool operator<(const VideoData&) const;
        };

        //! Audio I/O data.
        struct AudioData
        {
            AudioData();
            AudioData(
                const OTIO_NS::RationalTime&,
                const std::shared_ptr<audio::Audio>&);

            OTIO_NS::RationalTime time = time::invalidTime;
            std::shared_ptr<audio::Audio> audio;

            bool operator==(const AudioData&) const;
            bool operator!=(const AudioData&) const;
            bool operator<(const AudioData&) const;
        };

        //! Options.
        typedef std::map<std::string, std::string> Options;

        //! Merge options.
        Options merge(const Options&, const Options&);
    } // namespace io
} // namespace tl

#include <tlIO/IOInline.h>
