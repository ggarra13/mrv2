// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once


#include "mrvWidgets/mrvBackend.h"

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
#  include "mrvVoice/mrvAnnotation.h"
#endif

#include <tlTimeline/Player.h>

#include <tlDraw/Annotation.h>

namespace mrv
{
    using namespace tl;

    //! FLTK based timeline player.
    class TimelinePlayer
    {

        void _init(
            const std::shared_ptr<timeline::Player>&,
            const std::shared_ptr<system::Context>&);

    public:
        TimelinePlayer(
            const std::shared_ptr<timeline::Player>&,
            const std::shared_ptr<system::Context>&);

        virtual ~TimelinePlayer();

        //! Get the context.
        const std::weak_ptr<system::Context>& getContext() const;

        //! Get the timeline player.
        const std::shared_ptr<timeline::Player>& player() const;

        //! Get the timeline.
        const std::shared_ptr<timeline::Timeline>& timeline() const;

        //! Get the path.
        const tl::file::Path& path() const;

        //! Get the audio path.
        const tl::file::Path& audioPath() const;

        //! Get the timeline player options.
        const timeline::PlayerOptions& getPlayerOptions() const;

        //! Get the timeline options.
        const timeline::Options& getOptions() const;

        //! Get the timeline media Reference Key if any.
        const std::string getMediaReferenceKey() const;

        //! \name Information
        ///@{

        //! Get the time range.
        const OTIO_NS::TimeRange& timeRange() const;

        //! Get the I/O information. This information is retrieved from
        //! the first clip in the timeline.
        const tl::io::Info& ioInfo() const;

        ///@}

        //! \name Playback
        ///@{

        //! Get the default playback speed.
        double defaultSpeed() const;

        //! Get the playback speed.
        double speed() const;

        //! Get the playback mode.
        timeline::Playback playback() const;

        //! Are we stepping frames?
        bool isStepping() const;

        //! Get the playback loop mode.
        timeline::Loop loop() const;

        ///@}

        //! \name Time
        ///@{

        //! Get the current time.
        const OTIO_NS::RationalTime& currentTime() const;

        ///@}

        //! \name In/Out Points
        ///@{

        //! Get the in/out points range.
        const OTIO_NS::TimeRange& inOutRange() const;

        ///@}

        //! \name I/O Options
        ///@{

        ///@}

        //! \name Video
        ///@{

        //! Get the current video layer.
        int videoLayer() const;

        //! Get the video.
        const std::vector<timeline::VideoFrame>& currentVideo() const;

        ///@}

        //! \name Cache
        ///@{

        //! Get the cache options.
        const timeline::PlayerCacheOptions& cacheOptions() const;

        //! Get the cache information.
        const timeline::PlayerCacheInfo& cacheInfo() const;

        //! Clear the cache.
        void clearCache();

        //! Update video cache.
        void updateVideoCache(const OTIO_NS::RationalTime& time);

        ///@}

        //! \name Audio
        ///@{

        //! Get the audio volume.
        float volume() const;

        //! Get the audio mute.
        bool isMuted() const;

        //! Get the audio sync offset (in seconds).
        double audioOffset() const;

        const std::vector<timeline::AudioFrame>& currentAudio() const;

        ///@}

        //! \name Playback
        ///@{

        //! Set the playback speed.
        void setSpeed(double);

        //! Set the playback mode.
        void setPlayback(tl::timeline::Playback, const bool scrubbing = false);

        //! Stop playback.
        void stop();

        //! Forward playback.
        void forward();

        //! Reverse playback.
        void reverse();

        //! Toggle playback.
        void togglePlayback();

        //! Set the playback loop mode.
        void setLoop(tl::timeline::Loop);

        ///@}

        //! \name Time
        ///@{

        //! Seek to the given time.
        void seek(const OTIO_NS::RationalTime&);

        //! Time action.
        void timeAction(tl::timeline::TimeAction);

        //! Go to the start time.
        void start();

        //! Go to the end time.
        void end();

        //! Go to the previous frame.
        void framePrev();

        //! Go to the next frame.
        void frameNext();

        ///@}

        //! \name In/Out Points
        ///@{

        //! Set the in/out points range.
        void setInOutRange(const OTIO_NS::TimeRange&);

        //! Set the in point to the current time.
        void setInPoint();

        //! Reset the in point
        void resetInPoint();

        //! Set the out point to the current time.
        void setOutPoint();

        //! Reset the out point
        void resetOutPoint();

        ///@}

        //! \name I/O
        ///@{

        //! Set the I/O options.
        void setIOOptions(const tl::io::Options&);

        ///@}

        //! \name Comparison
        ///@{

        //! Set the timelines for comparison.
        void
        setCompare(const std::vector<std::shared_ptr<timeline::Timeline> >&);

        //! Set the comparison time mode.
        void setCompareTime(timeline::CompareTimeMode);

        ///@}

        //! \name Video
        ///@{

        //! Set the current video layer.
        void setVideoLayer(int);

        //! Set the comparison video layers.
        void setCompareVideoLayers(const std::vector<int>&);

        ///@}

        //! \name Audio
        ///@{

        //! Set the audio volume.
        void setVolume(float);

        //! Set the audio mute.
        void setMute(bool);

        //! Set the audio sync offset (in seconds).
        void setAudioOffset(double);

        //! Sets the media reference key.
        void setMediaReferenceKey(const std::string&);

        ///@}

        //! \name Cache
        ///@{

        //! Set the cache options.
        void setCacheOptions(const tl::timeline::PlayerCacheOptions&);

        ///@}

        //! \name Playback
        ///@{

        //! This signal is emitted when the playback speed is changed.
        void speedChanged(double);

        //! This signal is emitted when the playback mode is changed.
        void playbackChanged(tl::timeline::Playback);

        //! This signal is emitted when the playback loop mode is changed.
        void loopChanged(tl::timeline::Loop);

        //! This signal is emitted when the current time is changed.
        void currentTimeChanged(const OTIO_NS::RationalTime&);

        //! This signal is emitted when the in/out points range is changed.
        void inOutRangeChanged(const OTIO_NS::TimeRange&);

        ///@}

        //! \name Audio
        ///@{

        //! This signal is emitted when the audio volume is changed.
        void volumeChanged(float);

        //! This signal is emitted when the audio mute is changed.
        void muteChanged(bool);

        //! This signal is emitted when the audio sync offset is changed.
        void audioOffsetChanged(double);

        ///@}

        //! \name Cache
        ///@{

        //! This signal is emitted when the cache options have changed.
        void cacheOptionsChanged(const tl::timeline::PlayerCacheOptions&);

        //! This signal is emitted when the cache information has changed.
        void cacheInfoChanged(const tl::timeline::PlayerCacheInfo&);

        ///@}

        const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&
        getTimeline() const;

        //! Set the timeline.
        void
        setTimeline(const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&);

        //! \name Viewport link
        ///@{

        void setTimelineViewport(MyViewport*);

        ///@}

        //! Record an in-place change to a shape so it can be undone.
        //! `before` is a clone() taken before editing began.
        void commitShapeEdit(const std::shared_ptr<draw::Annotation>&,
                             const std::shared_ptr<draw::Shape>& current,
                             const std::shared_ptr<draw::Shape>& before);

        //! Returns whether there's annotations in the player.
        bool hasAnnotations() const;

        //! Return a list of annotation times
        const std::vector< OTIO_NS::RationalTime > getAnnotationTimes() const;

        //! @{

        //! Get annotation for a specific time or nullptr if not available.
        std::shared_ptr< draw::Annotation >
        getAnnotation(const OTIO_NS::RationalTime&) const;

        //! Get annotation for current time
        std::shared_ptr< draw::Annotation > getAnnotation() const;

        //! Get undo annotation for current time
        std::shared_ptr< draw::Annotation > getUndoAnnotation() const;

        //! Create annotation for current time
        std::shared_ptr< draw::Annotation >
        createAnnotation(const bool all_frames = false);

        //! Get list of annotations for between previous ghosting and
        //! next ghosting from current time.
        std::vector< std::shared_ptr< draw::Annotation >>
        getAnnotations(const int from = 1, const int to = 1) const;

        //! Get all annotations in timeline player.
        std::vector< std::shared_ptr< draw::Annotation >>
        getAllAnnotations() const;

        //! Set frame annotations in timeline player for current frame (time).
        void setFrameAnnotation(const std::shared_ptr< draw::Annotation >&);

        //! Merge all annotations in timeline player with a new list.
        void mergeAllAnnotations(
            const std::vector< std::shared_ptr< draw::Annotation >>&);

        //! Set all annotations in timeline player.
        void setAllAnnotations(
            const std::vector< std::shared_ptr< draw::Annotation >>&);

        //! Remove an annotation from list.
        void removeAnnotation(const std::shared_ptr< draw::Annotation >&);

        //! Remove a shape from an annotation.
        bool removeShape(const std::shared_ptr<draw::Annotation>&,
                         const std::shared_ptr<draw::Shape>&);
        //! @}

        //! @{

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
        //! Returns whether there's voice annotations in the player.
        bool hasVoiceAnnotations() const;

        //! Get annotation for current time
        std::shared_ptr< voice::Annotation > getVoiceAnnotation() const;

        //! Get undo annotation for current time
        std::shared_ptr< voice::Annotation > getUndoVoiceAnnotation() const;

        //! Create annotation for current time
        std::shared_ptr< voice::Annotation >
        createVoiceAnnotation(const math::Vector2f& center,
                              const bool all_frames = false);

        //! Get list of annotations for between previous ghosting and
        //! next ghosting from current time.
        std::vector< std::shared_ptr<voice::Annotation > >
        getVoiceAnnotations(const int from = 1, const int to = 1) const;

        //! Get all annotations in timeline player.
        std::vector< std::shared_ptr<voice::Annotation > >
        getAllVoiceAnnotations() const;

        //! Set frame voice  annotations in timeline player for current frame
        void setFrameAnnotation(const std::shared_ptr< voice::Annotation >&);

        //! Set all voice annotations in timeline player.
        void setAllAnnotations(
            const std::vector< std::shared_ptr< voice::Annotation >>&);

        //! Remove a voice annotation from list.
        void removeAnnotation(const std::shared_ptr< voice::Annotation >&);
#endif

        //! @}

        //! Clear all annotations in timeline player for current frame (time).
        void clearFrameAnnotation(const OTIO_NS::RationalTime& time);

        //! Clear all annotations in timeline player for current frame (time).
        void clearFrameAnnotation();

        //! Clear all annotations in timeline player.
        void clearAllAnnotations();

        //! Undo the last annotation.
        draw::Annotation::Swap undoAnnotation();

        //! Redo the last annotation.
        draw::Annotation::Swap redoAnnotation();

        //! Returns whether annotation at current time can be undone.
        bool hasUndo() const;

        //! Returns whether annotation at current time can be redone.
        bool hasRedo() const;

        //! @}


    protected:
        template < typename T >
        void pushMessage(const std::string& command, const T& value);

        void timerEvent();

        static void timerEvent_cb(void* d);

    private:
        MyViewport* timelineViewport = nullptr;

        TLRENDER_PRIVATE();
    };
} // namespace mrv
