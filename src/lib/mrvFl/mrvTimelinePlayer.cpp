// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.


#include "mrvWidgets/mrViewer.h"

#include "mrvFl/mrvTimelinePlayer.h"
#include "mrvFl/mrvPreferences.h"
#include "mrvFl/mrvIO.h"

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
#    include "mrvVoice/mrvAnnotation.h"
#endif

#include "mrvPanels/mrvPanelsCallbacks.h"

#include "mrvNetwork/mrvTCP.h"

#ifdef MRV2_NETWORK
#    include "mrvCore/mrvBackend.h"
#    if defined(VULKAN_BACKEND)
#        include "mrvVk/mrvVkJson.h"
#    elif defined(OPENGL_BACKEND)
#        include "mrvGL/mrvGLJson.h"
#    endif
#endif

#include "mrvCore/mrvMath.h"

#include <tlDraw/Annotation.h>

#include <algorithm>

#include <tlCore/Math.h>
#include <tlCore/Time.h>

#include <FL/Fl.H>


namespace
{
    const char* kModule = "player";
    const double kOTIOFuzzy = 1e-5;
}

namespace
{
    // 120 fps per seconds
    const double kTimeout = 0.0083333;
}

namespace mrv
{
    namespace
    {
        struct StopData
        {
            TimelinePlayer* player;
            double speed;
            OTIO_NS::RationalTime time;
        };

        void stop_playback_cb(StopData* data)
        {
            auto player = data->player;
            player->player()->setPlayback(timeline::Playback::Stop);
            player->seek(data->time);
            player->setSpeed(data->speed);
            panel::redrawThumbnails();
            delete data;
        }


        using AnnotationList = std::vector<std::shared_ptr<draw::Annotation> >;

        AnnotationList::iterator
        findAt(AnnotationList& list, const OTIO_NS::RationalTime& time)
        {
            return std::find_if(
                list.begin(), list.end(),
                [time](const auto& a)
                    { return a->time.almost_equal(time, kOTIOFuzzy); });
        }

        //! Take an annotation that has no shapes left out of the timeline,
        //! but keep it (with its undo/redo history) so undo and redo can
        //! bring it back.  There is one parked annotation per time.
        void parkEmptyAnnotation(
            AnnotationList& annotations, AnnotationList& parked,
            const std::shared_ptr<draw::Annotation>& annotation)
        {
            const auto time = annotation->time;
            annotations.erase(
                std::remove(annotations.begin(), annotations.end(),
                            annotation),
                annotations.end());

            auto old = findAt(parked, time);
            if (old != parked.end())
                parked.erase(old);
            parked.push_back(annotation);
        }

    } // namespace

    struct TimelinePlayer::Private
    {
        std::shared_ptr<timeline::Player> player;

        std::shared_ptr<observer::ValueObserver<double> > speedObserver;
        std::shared_ptr<observer::ValueObserver<timeline::Playback> >
            playbackObserver;
        std::shared_ptr<observer::ValueObserver<timeline::Loop> > loopObserver;
        std::shared_ptr<observer::ValueObserver<OTIO_NS::RationalTime> >
            currentTimeObserver;
        std::shared_ptr<observer::ValueObserver<timeline::PlayerCacheOptions> >
            cacheOptionsObserver;
        std::shared_ptr<observer::ValueObserver<timeline::PlayerCacheInfo> >
            cacheInfoObserver;

        //! Variable used to mark stepping behavior so the playback happens in
        //! 1/rate of time to play audio while stepping back/fwd.
        bool isStepping = false;

        //! Measuring timer
#ifdef DEBUG_SPEED
        std::chrono::time_point<std::chrono::high_resolution_clock> start_time;
#endif

        //! List of annotations ( drawings/text per time ).
        std::vector<std::shared_ptr<draw::Annotation> > annotations;

        //! Clear-all/clear-frame snapshot
        std::vector<std::shared_ptr<draw::Annotation> > undoAnnotations;

        //! Emptied by undo, one per time
        std::vector<std::shared_ptr<draw::Annotation> > redoAnnotations;

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
        //! List of voice annotations.
        std::vector<std::shared_ptr<voice::Annotation> > voiceAnnotations;

        //! Last voice annotation undone.
        std::vector<std::shared_ptr<voice::Annotation> > undoVoiceAnnotations;
#endif
    };

    void TimelinePlayer::_init(
        const std::shared_ptr<timeline::Player>& player,
        const std::shared_ptr<system::Context>& context)
    {
        TLRENDER_P();

        p.player = player;

        timeline::Loop loop = static_cast<timeline::Loop>(
            App::ui->uiPrefs->LoopMode->value());
        p.player->setLoop(loop);

        p.speedObserver = observer::ValueObserver<double>::create(
            p.player->observeSpeed(),
            [this](double value) { speedChanged(value); });

        p.playbackObserver =
            observer::ValueObserver<timeline::Playback>::create(
                p.player->observePlayback(),
                [this](timeline::Playback value) { playbackChanged(value); });

        p.loopObserver = observer::ValueObserver<timeline::Loop>::create(
            p.player->observeLoop(),
            [this](timeline::Loop value) { loopChanged(value); });

        p.currentTimeObserver =
            observer::ValueObserver<OTIO_NS::RationalTime>::create(
                p.player->observeCurrentTime(),
                [this](const OTIO_NS::RationalTime& value)
                    { currentTimeChanged(value); });

        p.cacheOptionsObserver =
            observer::ValueObserver<timeline::PlayerCacheOptions>::create(
                p.player->observeCacheOptions(),
                [this](const timeline::PlayerCacheOptions& value)
                    { cacheOptionsChanged(value); });

        p.cacheInfoObserver =
            observer::ValueObserver<timeline::PlayerCacheInfo>::create(
                p.player->observeCacheInfo(),
                [this](const timeline::PlayerCacheInfo& value)
                    { cacheInfoChanged(value); });

#ifdef DEBUG_SPEED
        p.start_time = std::chrono::high_resolution_clock::now();
#endif

        Fl::add_timeout(kTimeout, (Fl_Timeout_Handler)timerEvent_cb, this);
    }

    TimelinePlayer::TimelinePlayer(
        const std::shared_ptr<timeline::Player>& player,
        const std::shared_ptr<system::Context>& context) :
        _p(new Private)
    {
        _init(player, context);
    }

    TimelinePlayer::~TimelinePlayer()
    {
        Fl::remove_timeout((Fl_Timeout_Handler)timerEvent_cb, this);
    }

    const std::weak_ptr<system::Context>& TimelinePlayer::getContext() const
    {
        return _p->player->getContext();
    }

    const std::shared_ptr<timeline::Player>& TimelinePlayer::player() const
    {
        return _p->player;
    }

    const std::shared_ptr<timeline::Timeline>& TimelinePlayer::timeline() const
    {
        return _p->player->getTimeline();
    }

    const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&
    TimelinePlayer::getTimeline() const
    {
        return _p->player->getTimeline()->getTimeline();
    }

    void TimelinePlayer::setTimeline(
        const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>& timeline)
    {
        _p->player->setTimeline(timeline);
    }

    const file::Path& TimelinePlayer::path() const
    {
        return _p->player->getPath();
    }

    const file::Path& TimelinePlayer::audioPath() const
    {
        return _p->player->getAudioPath();
    }

    const timeline::PlayerOptions& TimelinePlayer::getPlayerOptions() const
    {
        return _p->player->getPlayerOptions();
    }

    const timeline::Options& TimelinePlayer::getOptions() const
    {
        return _p->player->getOptions();
    }

    const std::string TimelinePlayer::getMediaReferenceKey() const
    {
        std::string out;
        auto timeline = this->timeline();
        if (timeline)
        {
            out = timeline->getMediaReferenceKey();
        }
        return out;
    }

    const OTIO_NS::TimeRange& TimelinePlayer::timeRange() const
    {
        return _p->player->getTimeRange();
    }

    const tl::io::Info TimelinePlayer::ioInfo() const
    {
        return _p->player->getIOInfo();
    }

    double TimelinePlayer::defaultSpeed() const
    {
        return _p->player->getDefaultSpeed();
    }

    double TimelinePlayer::speed() const
    {
        return _p->player->observeSpeed()->get();
    }

    timeline::Playback TimelinePlayer::playback() const
    {
        return _p->player->observePlayback()->get();
    }

    timeline::Loop TimelinePlayer::loop() const
    {
        return _p->player->observeLoop()->get();
    }

    const OTIO_NS::RationalTime& TimelinePlayer::currentTime() const
    {
        return _p->player->observeCurrentTime()->get();
    }

    const OTIO_NS::TimeRange& TimelinePlayer::inOutRange() const
    {
        return _p->player->observeInOutRange()->get();
    }

    const std::vector<timeline::VideoFrame>& TimelinePlayer::currentVideo() const
    {
        return _p->player->getCurrentVideo();
    }

    float TimelinePlayer::volume() const
    {
        return _p->player->observeVolume()->get();
    }

    bool TimelinePlayer::isMuted() const
    {
        return _p->player->observeMute()->get();
    }

    double TimelinePlayer::audioOffset() const
    {
        return _p->player->observeAudioOffset()->get();
    }

    const std::vector<timeline::AudioFrame>&
    TimelinePlayer::currentAudio() const
    {
        return _p->player->observeCurrentAudio()->get();
    }

    const timeline::PlayerCacheOptions& TimelinePlayer::cacheOptions() const
    {
        return _p->player->observeCacheOptions()->get();
    }

    const timeline::PlayerCacheInfo& TimelinePlayer::cacheInfo() const
    {
        return _p->player->observeCacheInfo()->get();
    }

    template < typename T >
    void TimelinePlayer::pushMessage(const std::string& command, const T& value)
    {
#ifdef MRV2_NETWORK
        bool send = App::ui->uiPrefs->SendTimeline->value();
        if (send)
        {
            Message message = {{"command", command}, {"value", value}};
            tcp->pushMessage(message);
        }
#endif
    }

    void TimelinePlayer::updateVideoCache(const OTIO_NS::RationalTime& time)
    {
        pushMessage("updateVideoCache", time);
        _p->player->updateVideoCache(time);
        panel::redrawThumbnails(true);
    }

    void TimelinePlayer::clearCache()
    {
        pushMessage("clearCache", 0);
        _p->player->clearCache();
    }

    void TimelinePlayer::setSpeed(double value)
    {
        pushMessage("setSpeed", value);

        _p->player->setSpeed(value);

        if (panel::imageInfoPanel)
            panel::imageInfoPanel->refresh();
    }

    void TimelinePlayer::setPlayback(const timeline::Playback value,
                                     const bool scrubbing)
    {
        pushMessage("seek", currentTime());
        pushMessage("setPlayback", value);
        _p->player->setPlayback(value);

        if (value == timeline::Playback::Stop)
        {
            _p->isStepping = false;
            // Send a seek request to make sure we are at the right time
            pushMessage("seek", currentTime());
            if (!scrubbing)
                panel::redrawThumbnails();
        }
    }

    void TimelinePlayer::stop()
    {
        setPlayback(timeline::Playback::Stop);
    }

    void TimelinePlayer::forward()
    {
        pushMessage("setPlayback", timeline::Playback::Forward);
        _p->player->setPlayback(timeline::Playback::Forward);
    }

    void TimelinePlayer::reverse()
    {
        pushMessage("setPlayback", timeline::Playback::Reverse);
        _p->player->setPlayback(timeline::Playback::Reverse);
    }

    void TimelinePlayer::togglePlayback()
    {
        setPlayback(
            timeline::Playback::Stop == _p->player->observePlayback()->get()
            ? timeline::Playback::Forward
            : timeline::Playback::Stop);
    }

    void TimelinePlayer::setLoop(timeline::Loop value)
    {
        Message m = value;
        pushMessage("setLoop", m);
        _p->player->setLoop(value);
    }

    void TimelinePlayer::seek(const OTIO_NS::RationalTime& value)
    {
        pushMessage("seek", value);
        _p->player->seek(value);
        if (timelineViewport)
            timelineViewport->updateUndoRedoButtons();
    }

    void TimelinePlayer::timeAction(timeline::TimeAction value)
    {
        _p->player->timeAction(value);
    }

    void TimelinePlayer::start()
    {
        pushMessage("start", 0);
        _p->player->start();
        panel::redrawThumbnails();
        if (timelineViewport)
            timelineViewport->updateUndoRedoButtons();
    }

    void TimelinePlayer::end()
    {
        pushMessage("end", 0);
        _p->player->end();
        panel::redrawThumbnails();
        if (timelineViewport)
            timelineViewport->updateUndoRedoButtons();
    }

    bool TimelinePlayer::isStepping() const
    {
        return _p->isStepping;
    }

    void TimelinePlayer::framePrev()
    {
        TLRENDER_P();

        pushMessage("framePrev", 0);

        if (isMuted())
            return p.player->framePrev();

        p.isStepping = true;
        const auto oneFrame =
            OTIO_NS::RationalTime(1.0, timeRange().duration().rate());
        auto time = currentTime() - oneFrame;
        if (time <= inOutRange().start_time())
        {
            switch (loop())
            {
            case timeline::Loop::Once:
                time = currentTime();
                break;
            case timeline::Loop::PingPong:
                time = inOutRange().start_time() + oneFrame;
                break;
            case timeline::Loop::Loop:
            default:
                time = inOutRange().end_time_exclusive() - oneFrame;
                break;
            }
        }

        p.player->setPlayback(timeline::Playback::Reverse);
        StopData* data = new StopData;
        data->player = this;
        data->time = time;
        data->speed = speed();

        Fl::add_timeout(
            1.0 / speed(), (Fl_Timeout_Handler)stop_playback_cb, data);
    }

    void TimelinePlayer::frameNext()
    {
        TLRENDER_P();

        pushMessage("frameNext", 0);

        if (isMuted())
            return p.player->frameNext();

        p.isStepping = true;
        const auto oneFrame =
            OTIO_NS::RationalTime(1.0, timeRange().duration().rate());
        auto time = currentTime() + oneFrame;

        if (time >= inOutRange().end_time_exclusive())
        {
            switch (loop())
            {
            case timeline::Loop::Once:
                time = currentTime();
                break;
            case timeline::Loop::PingPong:
                time = inOutRange().end_time_exclusive() - oneFrame;
                break;
            case timeline::Loop::Loop:
            default:
                time = inOutRange().start_time();
                break;
            }
        }

        p.player->setPlayback(timeline::Playback::Forward);
        StopData* data = new StopData;
        data->player = this;
        data->time = time;
        data->speed = speed();
        Fl::add_timeout(
            1.75 / speed(), (Fl_Timeout_Handler)stop_playback_cb, data);
    }

    void TimelinePlayer::setInOutRange(const OTIO_NS::TimeRange& value)
    {
        pushMessage("setInOutRange", value);
        _p->player->setInOutRange(value);
    }

    void TimelinePlayer::setInPoint()
    {
        pushMessage("setInPoint", 0);
        _p->player->setInPoint();
    }

    void TimelinePlayer::resetInPoint()
    {
        pushMessage("resetInPoint", 0);
        _p->player->resetInPoint();
    }

    void TimelinePlayer::setOutPoint()
    {
        pushMessage("setOutPoint", 0);
        _p->player->setOutPoint();
    }

    void TimelinePlayer::resetOutPoint()
    {
        pushMessage("resetOutPoint", 0);
        _p->player->resetOutPoint();
    }

    int TimelinePlayer::videoLayer() const
    {
        auto model = App::app->filesModel();
        auto Aitem = model->observeA()->get();
        if (!Aitem)
            return 0;
        return Aitem->videoLayer;
    }

    void TimelinePlayer::setIOOptions(const io::Options& value)
    {
        _p->player->setIOOptions(value);
    }

    void TimelinePlayer::setCompare(
        const std::vector<std::shared_ptr<timeline::Timeline> >& value)
    {
        _p->player->setCompare(value);
    }

    void TimelinePlayer::setCompareTime(timeline::CompareTimeMode value)
    {
        _p->player->setCompareTime(value);
    }

    void TimelinePlayer::setVideoLayer(int value)
    {
        if (!app::soporta_layers && value > 0)
            return;

        pushMessage("setVideoLayer", value);
        _p->player->setVideoLayer(value);
    }

    void TimelinePlayer::setCompareVideoLayers(const std::vector<int>& value)
    {
        _p->player->setCompareVideoLayers(value);
    }

    void TimelinePlayer::setVolume(float value)
    {
        _p->player->setVolume(value);
    }

    void TimelinePlayer::setMute(bool value)
    {
        _p->player->setMute(value);
    }

    void TimelinePlayer::setAudioOffset(double value)
    {
        bool send = App::ui->uiPrefs->SendAudio->value();
        if (send)
            tcp->pushMessage("setAudioOffset", value);
        _p->player->setAudioOffset(value);
    }

    void TimelinePlayer::setMediaReferenceKey(const std::string& value)
    {
        auto timeline = this->timeline();
        if (!timeline)
            return;

        bool send = App::ui->uiPrefs->SendUI->value();
        if (send)
            pushMessage("setMediaReferenceKey", value);

        timeline->setMediaReferenceKey(value);
    }

    void TimelinePlayer::setTimelineViewport(MyViewport* view)
    {
        timelineViewport = view;
    }

    //! \name Playback
    ///@{

    //! This signal is emitted when the playback speed is changed.
    void TimelinePlayer::speedChanged(double fps)
    {
#ifdef __EMSCRIPTEN__
        auto c = App::ui;
#else
        TimelineClass* c = App::ui->uiTimeWindow;
#endif
        c->uiFPS->value(fps);
    }

    //! This signal is emitted when the playback mode is changed.
    void TimelinePlayer::playbackChanged(tl::timeline::Playback value)
    {
        if (timelineViewport)
            timelineViewport->updatePlaybackButtons();
    }

    //! This signal is emitted when the playback loop mode is changed.
    void TimelinePlayer::loopChanged(tl::timeline::Loop value)
    {
#ifdef __EMSCRIPTEN__
        auto c = App::ui;
#else
        TimelineClass* c = App::ui->uiTimeWindow;
#endif
        c->uiLoopMode->value(static_cast<int>(value));
        c->uiLoopMode->do_callback();
    }

    //! This signal is emitted when the current time is changed.
    void TimelinePlayer::currentTimeChanged(const OTIO_NS::RationalTime& value)
    {
        auto timeline = App::ui->uiTimeline;
        timeline->redraw();
#ifdef __EMSCRIPTEN__
        auto c = App::ui;
#else
        TimelineClass* c = App::ui->uiTimeWindow;
#endif
        c->uiFrame->setTime(value);
    }

    ///@}

    //! \name Video
    ///@{

    //! This signal is emitted when the cache options have changed.
    void
    TimelinePlayer::cacheOptionsChanged(const tl::timeline::PlayerCacheOptions&)
    {
        if (!timelineViewport)
            return;
        timelineViewport->cacheChangedCallback();
    }

    //! This signal is emitted when the cache information has changed.
    void TimelinePlayer::cacheInfoChanged(const tl::timeline::PlayerCacheInfo&)
    {
        if (!timelineViewport)
            return;
        timelineViewport->cacheChangedCallback();
    }

    bool TimelinePlayer::hasAnnotations() const
    {
#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
        return !_p->annotations.empty() || !_p->voiceAnnotations.empty();
#else
        return !_p->annotations.empty();
#endif
    }

    const std::vector< OTIO_NS::RationalTime >
    TimelinePlayer::getAnnotationTimes() const
    {
        TLRENDER_P();

        std::vector< OTIO_NS::RationalTime > times;
        for (auto annotation : p.annotations)
        {
            times.push_back(annotation->time);
        }
#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
        for (auto annotation : p.voiceAnnotations)
        {
            times.push_back(annotation->time);
        }
#endif
        return times;
    }

    std::vector< std::shared_ptr< draw::Annotation > >
    TimelinePlayer::getAnnotations(const int previous, const int next) const
    {
        TLRENDER_P();

        const auto& time = currentTime();
        const int64_t frame = time.value();

        std::vector< std::shared_ptr< draw::Annotation > > annotations;

        auto found = p.annotations.begin();

        while (found != p.annotations.end())
        {
            found = std::find_if(
                found, p.annotations.end(),
                [frame, previous, next](const auto& a)
                    {
                        if (a->allFrames)
                            return true;
                        const int64_t start = frame - previous;
                        const int64_t end = frame + next;
                        return (frame > start && frame < end);
                    });

            if (found != p.annotations.end())
            {
                annotations.push_back(*found);
                ++found;
            }
        }
        return annotations;
    }

    std::shared_ptr< draw::Annotation >
    TimelinePlayer::getAnnotation(const OTIO_NS::RationalTime& time) const
    {
        TLRENDER_P();

        //! Don't allow getting annotations while playing
        if (playback() != timeline::Playback::Stop)
            return nullptr;

        const auto found = std::find_if(
            p.annotations.begin(), p.annotations.end(),
            [time](const auto& a) { return a->time.almost_equal(time, kOTIOFuzzy); });

        if (found == p.annotations.end())
        {
            return nullptr;
        }
        else
        {
            return *found;
        }
    }

    std::shared_ptr< draw::Annotation > TimelinePlayer::getAnnotation() const
    {
        return getAnnotation(currentTime());
    }

    std::shared_ptr< draw::Annotation > TimelinePlayer::getUndoAnnotation() const
    {
        TLRENDER_P();

        //! Don't allow getting annotations while playing
        if (playback() != timeline::Playback::Stop)
            return nullptr;

        const auto& time = currentTime();

        const auto found = std::find_if(
            p.undoAnnotations.begin(), p.undoAnnotations.end(),
            [time](const auto& a) { return a->time.almost_equal(time, kOTIOFuzzy); });

        if (found == p.undoAnnotations.end())
        {
            return nullptr;
        }
        else
        {
            return *found;
        }
    }

    std::shared_ptr< draw::Annotation >
    TimelinePlayer::createAnnotation(const bool all_frames)
    {
        TLRENDER_P();

        // Don't allow creating annotations while playing.  Stop playback first.
        if (playback() != timeline::Playback::Stop)
        {
            // Stop playback without updating thumbnails.
            setPlayback(timeline::Playback::Stop, true);
        }

        auto time = currentTime();

        auto found = std::find_if(
            p.annotations.begin(), p.annotations.end(),
            [time](const auto& a) { return a->time.almost_equal(time, kOTIOFuzzy); });

        if (found == p.annotations.end())
        {
            auto stale = findAt(p.redoAnnotations, time);
            if (stale != p.redoAnnotations.end())
                p.redoAnnotations.erase(stale);

            auto annotation =
                std::make_shared< draw::Annotation >(time, all_frames);
            p.annotations.push_back(annotation);

#ifdef MRV2_NETWORK
            bool send = App::ui->uiPrefs->SendAnnotations->value();
            if (send)
                tcp->pushMessage("Create Annotation", all_frames);
#endif
            return annotation;
        }
        else
        {
            auto annotation = *found;
            if (!annotation->allFrames && !all_frames)
            {
                throw std::runtime_error(
                    _("Annotation already existed at this time"));
            }
            return annotation;
        }
    }

    //! Get all annotations in timeline player
    std::vector< std::shared_ptr< draw::Annotation >>
    TimelinePlayer::getAllAnnotations() const
    {
        return _p->annotations;
    }

    void TimelinePlayer::setAllAnnotations(
        const std::vector<std::shared_ptr<draw::Annotation > >& value)
    {
        _p->annotations = value;
        _p->undoAnnotations.clear();
        _p->redoAnnotations.clear();
    }

    void TimelinePlayer::mergeAllAnnotations(
        const std::vector<std::shared_ptr<draw::Annotation > >& values)
    {
        TLRENDER_P();

        for (const auto& incomingAnnotation : values)
        {
            if (!incomingAnnotation)
                continue;

            // Search for an existing annotation at the exact same time
            auto found = std::find_if(
                p.annotations.begin(), p.annotations.end(),
                [&incomingAnnotation](const std::shared_ptr<draw::Annotation>& a)
                {
                    return a->time.almost_equal(incomingAnnotation->time,
                                                kOTIOFuzzy);
                });

            if (found != p.annotations.end())
            {
                // Clash exists: merge shapes into the existing annotation
                auto& existingAnnotation = *found;

                existingAnnotation->shapes.insert(
                    existingAnnotation->shapes.end(),
                    incomingAnnotation->shapes.begin(),
                    incomingAnnotation->shapes.end()
                );

                // Clear the local undo buffer since new shapes were added
                // (Matches the behavior of Annotation::push_back)
                existingAnnotation->undo_edits.clear();
            }
            else
            {
                // No clash: append the new annotation
                p.annotations.push_back(incomingAnnotation);
            }
        }

        // Clear global undo annotations since the timeline state has been modified externally
        p.undoAnnotations.clear();
        p.redoAnnotations.clear();
    }

    void TimelinePlayer::clearFrameAnnotation(const OTIO_NS::RationalTime& time)
    {
        TLRENDER_P();

        auto stale = findAt(p.redoAnnotations, time);
        if (stale != p.redoAnnotations.end())
            p.redoAnnotations.erase(stale);

        auto found = std::find_if(
            p.annotations.begin(), p.annotations.end(),
            [time](const auto& a) { return a->time.almost_equal(time, kOTIOFuzzy); });

        if (found != p.annotations.end())
        {
            p.undoAnnotations = p.annotations;
            p.annotations.erase(found);
        }
    }

    void TimelinePlayer::clearFrameAnnotation()
    {
        TLRENDER_P();

        const auto& time = currentTime();

        clearFrameAnnotation(time);
    }

    void TimelinePlayer::clearAllAnnotations()
    {
        _p->undoAnnotations = _p->annotations;
        _p->annotations.clear();
        _p->redoAnnotations.clear();
    }

    void TimelinePlayer::removeAnnotation(
        const std::shared_ptr< draw::Annotation >& annotation)
    {
        TLRENDER_P();

        p.undoAnnotations = p.annotations;
        p.annotations.erase(
            std::remove(p.annotations.begin(), p.annotations.end(), annotation),
            p.annotations.end());
    }

    draw::Annotation::Swap TimelinePlayer::undoAnnotation()
    {
        TLRENDER_P();

        auto annotation = getAnnotation();
        if (!annotation)
        {
            // An annotation parked because its last shape was deleted (or
            // undone) may still have something to undo, like the deletion.
            if (playback() == timeline::Playback::Stop)
            {
                auto it = findAt(p.redoAnnotations, currentTime());
                if (it != p.redoAnnotations.end() && (*it)->hasUndo())
                {
                    annotation = *it;
                    p.redoAnnotations.erase(it);
                    p.annotations.push_back(annotation);
                }
            }
        }
        if (!annotation)
        {
            // Undo of a clear-frame / clear-all.
            if (!p.undoAnnotations.empty())
            {
                p.annotations = p.undoAnnotations;
                p.undoAnnotations.clear();
            }
            return {};
        }

        const auto swap = annotation->undo();

        // No shapes left at this time: remove the annotation from the
        // timeline, but keep it (with its redo history) for redo.
        if (annotation->empty())
            parkEmptyAnnotation(p.annotations, p.redoAnnotations, annotation);
        return swap;
    }

    draw::Annotation::Swap TimelinePlayer::redoAnnotation()
    {
        TLRENDER_P();

        auto annotation = getAnnotation();
        if (!annotation)
        {
            if (playback() != timeline::Playback::Stop)
                return {};

            const auto time = currentTime();

            // 1. Annotation emptied by undo at this time: put it back.
            auto it = findAt(p.redoAnnotations, time);
            if (it != p.redoAnnotations.end() && (*it)->hasRedo())
            {
                annotation = *it;
                p.redoAnnotations.erase(it);
                p.annotations.push_back(annotation);
            }
            // 2. Redo of a clear-frame (previous behavior).
            else if ((annotation = getUndoAnnotation()))
            {
                p.annotations.push_back(annotation);
                p.undoAnnotations.clear();
            }
        }
        if (!annotation)
            return {};

        const auto swap = annotation->redo();

        // Redoing a deletion can empty the annotation again.
        if (annotation->empty())
            parkEmptyAnnotation(p.annotations, p.redoAnnotations, annotation);
        return swap;
    }

    bool TimelinePlayer::removeShape(
        const std::shared_ptr<draw::Annotation>& annotation,
        const std::shared_ptr<draw::Shape>& shape)
    {
        TLRENDER_P();

        if (!annotation || !annotation->removeShape(shape))
            return false;

        // A new edit invalidates a clear-frame / clear-all snapshot.
        p.undoAnnotations.clear();

        // No more shapes: remove the annotation from the timeline, keeping
        // it so that undo can bring the shape (and annotation) back.
        if (annotation->empty())
            parkEmptyAnnotation(p.annotations, p.redoAnnotations, annotation);

        if (timelineViewport)
            timelineViewport->updateUndoRedoButtons();
        return true;
    }

    void
    TimelinePlayer::setCacheOptions(const timeline::PlayerCacheOptions& value)
    {
        _p->player->setCacheOptions(value);
    }

    bool TimelinePlayer::hasUndo() const
    {
        TLRENDER_P();

        auto annotation = getAnnotation();
        if (!annotation)
        {
            if (!p.undoAnnotations.empty())
                return true;

            // Parked annotation (its last shape was deleted).
            auto list = p.redoAnnotations;      // copy: findAt takes non-const
            auto it = findAt(list, currentTime());
            return it != list.end() && (*it)->hasUndo();
        }
        return annotation->hasUndo();
    }

    bool TimelinePlayer::hasRedo() const
    {
        TLRENDER_P();

        auto annotation = getAnnotation();
        if (!annotation && playback() == timeline::Playback::Stop)
        {
            auto list = p.redoAnnotations;                 // copy: findAt takes non-const
            auto it = findAt(list, currentTime());
            if (it != list.end())
                annotation = *it;
            else
                annotation = getUndoAnnotation();
        }
        return annotation && annotation->hasRedo();
    }

#if defined(TLRENDER_FFMPEG) && !defined(__EMSCRIPTEN__)
    //! Get annotation for current time
    std::shared_ptr< voice::Annotation > TimelinePlayer::getVoiceAnnotation() const
    {
        TLRENDER_P();

        //! Don't allow getting annotations while playing
        if (playback() != timeline::Playback::Stop)
            return nullptr;

        const auto& time = currentTime();

        const auto found = std::find_if(
            p.voiceAnnotations.begin(), p.voiceAnnotations.end(),
            [time](const auto& a) { return a->time.almost_equal(time, kOTIOFuzzy); });

        if (found == p.voiceAnnotations.end())
        {
            return nullptr;
        }
        else
        {
            return *found;
        }
    }

    //! Get undo annotation for current time
    std::shared_ptr< voice::Annotation > TimelinePlayer::getUndoVoiceAnnotation() const
    {
        TLRENDER_P();

        //! Don't allow getting annotations while playing
        if (playback() != timeline::Playback::Stop)
            return nullptr;

        const auto& time = currentTime();

        const auto found = std::find_if(
            p.undoVoiceAnnotations.begin(), p.undoVoiceAnnotations.end(),
            [time](const auto& a) { return a->time.almost_equal(time, kOTIOFuzzy); });

        if (found == p.undoVoiceAnnotations.end())
        {
            return nullptr;
        }
        else
        {
            return *found;
        }
    }

    //! Create annotation for current time
    std::shared_ptr< voice::Annotation >
    TimelinePlayer::createVoiceAnnotation(const math::Vector2f& center,
                                          const bool all_frames)
    {
        TLRENDER_P();

        // Don't allow creating annotations while playing.  Stop playback first.
        if (playback() != timeline::Playback::Stop)
        {
            // Stop playback without updating thumbnails.
            setPlayback(timeline::Playback::Stop, true);
        }

        auto time = currentTime();

        auto found = std::find_if(
            p.voiceAnnotations.begin(), p.voiceAnnotations.end(),
            [time](const auto& a) { return a->time.almost_equal(time,
                                                                kOTIOFuzzy); });

        std::shared_ptr< voice::Annotation > annotation;
        if (found == p.voiceAnnotations.end())
        {
            annotation = std::make_shared< voice::Annotation >(time, all_frames);
            p.voiceAnnotations.push_back(annotation);
        }
        else
        {
            annotation = *found;
        }

        if (auto context = getContext().lock())
        {
            std::shared_ptr< voice::VoiceOver > voice =
                voice::VoiceOver::create(context, center);
            annotation->push_back(voice);
        }
        return annotation;
    }

    std::vector< std::shared_ptr< voice::Annotation > >
    TimelinePlayer::getVoiceAnnotations(const int previous, const int next) const
    {
        TLRENDER_P();

        std::vector< std::shared_ptr< voice::Annotation > > out;

        const auto& time = currentTime();
        const int64_t frame = time.value();


        auto found = p.voiceAnnotations.begin();

        while (found != p.voiceAnnotations.end())
        {
            found = std::find_if(
                found, p.voiceAnnotations.end(),
                [frame, previous, next](const auto& a)
                    {
                        if (a->allFrames)
                            return true;
                        const int64_t start = frame - previous;
                        const int64_t end = frame + next;
                        return (frame > start && frame < end);
                    });

            if (found != p.voiceAnnotations.end())
            {
                out.push_back(*found);
                ++found;
            }
        }
        return out;
    }

    std::vector< std::shared_ptr< voice::Annotation > >
    TimelinePlayer::getAllVoiceAnnotations() const
    {
        return _p->voiceAnnotations;
    }


    void TimelinePlayer::setAllAnnotations(
        const std::vector<std::shared_ptr<voice::Annotation > >& value)
    {
        _p->voiceAnnotations = value;
        _p->undoVoiceAnnotations.clear();
    }

    void TimelinePlayer::removeAnnotation(const std::shared_ptr< voice::Annotation >& voiceAnnotation)
    {
        TLRENDER_P();

        p.undoVoiceAnnotations = p.voiceAnnotations;
        p.voiceAnnotations.erase(
            std::remove(p.voiceAnnotations.begin(),
                        p.voiceAnnotations.end(), voiceAnnotation),
            p.voiceAnnotations.end());
    }
#endif

    void TimelinePlayer::commitShapeEdit(
        const std::shared_ptr<draw::Annotation>& annotation,
        const std::shared_ptr<draw::Shape>& current,
        const std::shared_ptr<draw::Shape>& before)
    {
        TLRENDER_P();
        if (!annotation)
            return;
        annotation->commitModify(current, before);
        p.undoAnnotations.clear();
        if (timelineViewport)
            timelineViewport->updateUndoRedoButtons();

#if defined(MRV2_NETWORK) && \
    (defined(VULKAN_BACKEND) || defined(OPENGL_BACKEND))
        // Send the edited shape (moved or rescaled) to the remote machines.
        // Shapes are identified by their index in the annotation, like in
        // "Remove Shape".
        if (App::ui->uiPrefs->SendAnnotations->value())
        {
            const auto& shapes = annotation->shapes;
            const auto it = std::find(shapes.begin(), shapes.end(), current);
            if (it != shapes.end())
            {
                Message shape = shapeToMessage(current);
                Message value = {
                    {"index", static_cast<int>(it - shapes.begin())},
                    {"shape", shape}};
                Message message;
                message["command"] = "Modify Shape";
                message["value"] = value;
                tcp->pushMessage(message);
            }
        }
#endif
    }

    void TimelinePlayer::timerEvent()
    {
        _p->player->tick();
        Fl::repeat_timeout(kTimeout, (Fl_Timeout_Handler)timerEvent_cb, this);
    }

    void TimelinePlayer::timerEvent_cb(void* d)
    {
        TimelinePlayer* t = static_cast< TimelinePlayer* >(d);
        t->timerEvent();
    }

} // namespace mrv
