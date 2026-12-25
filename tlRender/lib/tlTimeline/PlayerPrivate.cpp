// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#include <tlTimeline/PlayerPrivate.h>

#include <tlTimeline/Util.h>

#include <tlCore/StringFormat.h>

namespace tl
{
    namespace timeline
    {
        namespace
        {
            inline float fadeValue(double sample, double in, double out)
            {
                return (sample - in) / (out - in);
            }
        } // namespace

        void Player::Private::updateTimeRange()
        {
            const OTIO_NS::TimeRange& main = timeline->getTimeRange();
            const double rate = main.duration().rate();
            const CompareTimeMode mode = compareTime->get();

            OTIO_NS::RationalTime start = main.start_time();
            OTIO_NS::RationalTime end   = main.end_time_exclusive();
            OTIO_NS::RationalTime duration = main.duration();

            for (const auto& i : compare->get())
            {
                if (!i) continue;
                const auto& r = i->getTimeRange();
                if (CompareTimeMode::Relative == mode)
                {
                    // Time is A's time; B follows A, so only the length matters.
                    duration = std::max(duration, r.duration().rescaled_to(rate));
                }
                else
                {
                    start = std::min(start, r.start_time().rescaled_to(rate));
                    end   = std::max(end, r.end_time_exclusive().rescaled_to(rate));
                }
            }
            if (CompareTimeMode::Relative == mode)
                setTimeRange(OTIO_NS::TimeRange(main.start_time(), duration));
            else
                setTimeRange(OTIO_NS::TimeRange(start, end - start));
        }

        void Player::Private::setTimeRange(const OTIO_NS::TimeRange& value)
        {
            if (timeRange->setIfChanged(value))
            {
                std::unique_lock<std::mutex> lock(mutex.mutex);
                mutex.timeRange = value;
                mutex.clearRequests = true;
            }
        }

        OTIO_NS::RationalTime
        Player::Private::loopPlayback(const OTIO_NS::RationalTime& time)
        {
            OTIO_NS::RationalTime out = time;

            const auto& range = inOutRange->get();
            switch (loop->get())
            {
            case Loop::Loop:
            {
                bool looped = false;
                out = timeline::loop(out, range, &looped);
                if (looped)
                {
                    {
                        std::unique_lock<std::mutex> lock(mutex.mutex);
                        mutex.playbackStartTime = out;
                        mutex.playbackStartTimer =
                            std::chrono::steady_clock::now();
                    }
                    resetAudioTime();
                }
                break;
            }
            case Loop::Once:
            {
                const auto playbackValue = playback->get();
                if (out < range.start_time() &&
                    Playback::Reverse == playbackValue)
                {
                    out = range.start_time();
                    playback->setIfChanged(Playback::Stop);
                    {
                        std::unique_lock<std::mutex> lock(mutex.mutex);
                        mutex.playback = Playback::Stop;
                        mutex.clearRequests = true;
                    }
                }
                else if (
                    out > range.end_time_inclusive() &&
                    Playback::Forward == playbackValue)
                {
                    out = range.end_time_inclusive();
                    playback->setIfChanged(Playback::Stop);
                    {
                        std::unique_lock<std::mutex> lock(mutex.mutex);
                        mutex.playback = Playback::Stop;
                        mutex.clearRequests = true;
                    }
                }
                break;
            }
            case Loop::PingPong:
            {
                const auto playbackValue = playback->get();
                if (out < range.start_time() &&
                    Playback::Reverse == playbackValue)
                {
                    out = range.start_time();
                    playback->setIfChanged(Playback::Forward);
                    {
                        std::unique_lock<std::mutex> lock(mutex.mutex);
                        mutex.playback = Playback::Forward;
                        mutex.playbackStartTime = out;
                        mutex.playbackStartTimer =
                            std::chrono::steady_clock::now();
                        mutex.currentTime = currentTime->get();
                        mutex.clearRequests = true;
                        mutex.cacheDirection = CacheDirection::Forward;
                    }
                    resetAudioTime();
                }
                else if (
                    out > range.end_time_inclusive() &&
                    Playback::Forward == playbackValue)
                {
                    out = range.end_time_inclusive();
                    playback->setIfChanged(Playback::Reverse);
                    {
                        std::unique_lock<std::mutex> lock(mutex.mutex);
                        mutex.playback = Playback::Reverse;
                        mutex.playbackStartTime = out;
                        mutex.playbackStartTimer =
                            std::chrono::steady_clock::now();
                        mutex.currentTime = currentTime->get();
                        mutex.clearRequests = true;
                        mutex.cacheDirection = CacheDirection::Reverse;
                    }
                    resetAudioTime();
                }
                break;
            }
            default:
                break;
            }

            return out;
        }

        void Player::Private::clearRequests()
        {
            std::vector<std::vector<uint64_t> > ids(1 + thread.compare.size());
            for (const auto& i : thread.videoRequests)
            {
                for (size_t j = 0; j < i.second.size() && j < ids.size(); ++j)
                {
                    ids[j].push_back(i.second[j].id);
                }
            }
            for (const auto& i : thread.audioRequests)
            {
                ids[0].push_back(i.second.id);
            }
            timeline->cancelRequests(ids[0]);
            for (size_t i = 0; i < thread.compare.size(); ++i)
            {
                thread.compare[i]->cancelRequests(ids[i + 1]);
            }
            thread.videoRequests.clear();
            thread.audioRequests.clear();
        }

        void Player::Private::clearCache()
        {
            thread.videoCache.clear();
            {
                std::unique_lock<std::mutex> lock(mutex.mutex);
                mutex.cacheInfo = PlayerCacheInfo();
            }
            {
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                audioMutex.cache.clear();
            }
        }

        void Player::Private::invalidateVideoCache(
            const std::vector<OTIO_NS::TimeRange>& ranges)
        {
            const OTIO_NS::RationalTime inc(
                1.0, timeline->getTimeRange().duration().rate());
            for (const auto& range : ranges)
            {
                for (auto time = range.start_time();
                     time < range.end_time_exclusive();
                     time += inc)
                {
                    const auto i = thread.videoCache.find(time);
                    if (i == thread.videoCache.end())
                    {
                        continue;
                    }
                    // Only re-request what was actually standing in for a
                    // missing frame. Anything else here is already correct, and
                    // the composed-time math above can be off by a frame at the
                    // edges, so this is the real guard against re-reading
                    // something that was already fine.
                    bool wasMissing = false;
                    for (const auto& frame : i->second)
                    {
                        for (const auto& layer : frame.layers)
                        {
                            if (layer.missing)
                            {
                                wasMissing = true;
                                break;
                            }
                        }
                        if (wasMissing) break;
                    }
                    if (!wasMissing)
                    {
                        continue;
                    }
                    thread.videoCache.erase(i);
                    forwardRequests(time, time, inc, true);
                }
            }
        }

        size_t Player::Private::getVideoCacheMax() const
        {
            // This function returns the approximate number of video frames
            // that can fit in the cache. Note that this doesn't take into
            // account clips with different sizes or multiple tracks.
            size_t byteCount = 0;
            const io::Info& videoInfo = timeline->getIOInfo();
            if (thread.videoLayer >= 0 &&
                thread.videoLayer < static_cast<int>(videoInfo.video.size()))
            {
                byteCount += videoInfo.video[thread.videoLayer].getByteCount();

                // Add byte counts from timelines that are being compared.
                for (size_t i = 0; i < thread.compare.size(); ++i)
                {
                    const int compareLayer = i < thread.compareVideoLayers.size() ?
                                             thread.compareVideoLayers[i] :
                                             thread.videoLayer;
                    const io::Info& compareInfo = thread.compare[i]->getIOInfo();
                    if (compareLayer >= 0 &&
                        compareLayer < static_cast<int>(compareInfo.video.size()))
                    {
                        byteCount += compareInfo.video[compareLayer].getByteCount();
                    }
                }
            }

            return byteCount > 0 ?
                ((thread.cacheOptions.videoGB * memory::gigabyte) / byteCount) :
                0;
        }

        size_t Player::Private::getAudioCacheMax() const
        {
            // This function returns the approximate number seconds of audio
            // that can fit in the cache. Note that this doesn't take into
            // account clips with different sizes or multiple tracks.
            const size_t byteCount =
                thread.ioInfo.audio.sampleRate *
                thread.ioInfo.audio.getByteCount();

            return byteCount > 0 ?
                ((thread.cacheOptions.audioGB * memory::gigabyte) / byteCount) :
                0;
        }

        void Player::Private::reverseRequests(
            const OTIO_NS::RationalTime& start, const OTIO_NS::RationalTime& end,
            const OTIO_NS::RationalTime& inc)
        {
            const OTIO_NS::TimeRange& timeRange = timeline->getTimeRange();
            for (auto time = start; time >= end; time -= inc)
            {
                const auto i = thread.videoCache.find(time);
                if (i == thread.videoCache.end())
                {
                    const auto j = thread.videoRequests.find(time);
                    if (j == thread.videoRequests.end())
                    {
                        auto& request = thread.videoRequests[time];
                        request.clear();
                        io::Options ioOptions2 = thread.ioOptions;
                        ioOptions2["Layer"] =
                            string::Format("{0}").arg(thread.videoLayer);
                        request.push_back(timeline->getVideo(time, ioOptions2));
                        for (size_t i = 0; i < thread.compare.size(); ++i)
                        {
                            const OTIO_NS::RationalTime time2 =
                                timeline::getCompareTime(
                                    time, timeRange,
                                    thread.compare[i]->getTimeRange(),
                                    thread.compareTime);
                            ioOptions2["Layer"] = string::Format("{0}").arg(
                                i < thread.compareVideoLayers.size()
                                    ? thread.compareVideoLayers[i]
                                    : thread.videoLayer);
                            request.push_back(
                                thread.compare[i]->getVideo(time2, ioOptions2));
                        }
                    }
                }
            }
        }

        void Player::Private::forwardRequests(
            const OTIO_NS::RationalTime& start, const OTIO_NS::RationalTime& end,
            const OTIO_NS::RationalTime& inc, const bool clearFrame)
        {
            const OTIO_NS::TimeRange& timeRange = timeline->getTimeRange();
            for (OTIO_NS::RationalTime time = start; time <= end; time += inc)
            {
                const auto i = thread.videoCache.find(time);
                if (i == thread.videoCache.end())
                {
                    const auto j = thread.videoRequests.find(time);
                    if (j == thread.videoRequests.end())
                    {
                        auto& request = thread.videoRequests[time];
                        request.clear();
                        io::Options ioOptions2 = thread.ioOptions;
                        ioOptions2["Layer"] =
                            string::Format("{0}").arg(thread.videoLayer);
                        if (clearFrame)
                            ioOptions2["ClearFrame"] = "1";
                        request.push_back(timeline->getVideo(time, ioOptions2));
                        for (size_t i = 0; i < thread.compare.size(); ++i)
                        {
                            const OTIO_NS::RationalTime time2 =
                                timeline::getCompareTime(
                                    time, timeRange,
                                    thread.compare[i]->getTimeRange(),
                                    thread.compareTime);
                            ioOptions2["Layer"] = string::Format("{0}").arg(
                                i < thread.compareVideoLayers.size()
                                    ? thread.compareVideoLayers[i]
                                    : thread.videoLayer);
                            request.push_back(
                                thread.compare[i]->getVideo(time2, ioOptions2));
                        }
                    }
                }
            }
        }

        void Player::Private::finishedVideoRequests()
        {
            // Check for finished video.
            auto videoRequestsIt = thread.videoRequests.begin();
            while (videoRequestsIt != thread.videoRequests.end())
            {
                bool ready = true;
                for (auto videoRequestIt =
                         videoRequestsIt->second.begin();
                     videoRequestIt != videoRequestsIt->second.end();
                     ++videoRequestIt)
                {
                    ready &= videoRequestIt->future.valid() &&
                             videoRequestIt->future.wait_for(
                                 std::chrono::seconds(0)) ==
                                 std::future_status::ready;
                }
                if (ready)
                {
                    const OTIO_NS::RationalTime time = videoRequestsIt->first;
                    auto& videoCache = thread.videoCache[time];
                    videoCache.clear();
                    for (auto videoRequestIt =
                             videoRequestsIt->second.begin();
                         videoRequestIt !=
                         videoRequestsIt->second.end();
                         ++videoRequestIt)
                    {
                        auto videoFrame = videoRequestIt->future.get();
                        videoFrame.time = time;
                        videoCache.push_back(videoFrame);
                    }
                    videoRequestsIt =
                        thread.videoRequests.erase(videoRequestsIt);
                }
                else
                {
                    ++videoRequestsIt;
                }
            }
        }


        void Player::Private::finishedAudioRequests()
        {
            // Check for finished audio.
            auto audioRequestsIt = thread.audioRequests.begin();
            while (audioRequestsIt != thread.audioRequests.end())
            {
                if (audioRequestsIt->second.future.valid() &&
                    audioRequestsIt->second.future.wait_for(
                        std::chrono::seconds(0)) == std::future_status::ready)
                {
                    auto audioFrame = audioRequestsIt->second.future.get();
                    audioFrame.seconds = audioRequestsIt->first;
                    if (audioFrame.layers.empty())
                    {
                        // A frame with no layers is not "silence": the
                        // timeline always returns at least one layer for a
                        // successful request. It means the request failed
                        // or the timeline was stopped (e.g., in the middle
                        // of Timeline::setTimeline()). Do not cache it, or
                        // this second stays silent until the cache is
                        // cleared; it is requested again by cacheUpdate().
                        audioRequestsIt =
                            thread.audioRequests.erase(audioRequestsIt);
                        continue;
                    }
                    {
                        std::unique_lock<std::mutex> lock(audioMutex.mutex);
                        audioMutex.cache[audioRequestsIt->first] =
                            audioFrame;
                    }
                    audioRequestsIt =
                        thread.audioRequests.erase(audioRequestsIt);
                }
                else
                {
                    ++audioRequestsIt;
                }
            }
        }

        void Player::Private::cacheUpdate()
        {
            // Get the video ranges to be cached.
            const OTIO_NS::TimeRange& timeRange = timeline->getTimeRange();
            const OTIO_NS::RationalTime readAheadDivided(
                thread.cacheOptions.readAhead.value() /
                    static_cast<double>(1 + thread.compare.size()),
                thread.cacheOptions.readAhead.rate());
            const OTIO_NS::RationalTime readAheadRescaled =
                readAheadDivided.rescaled_to(timeRange.duration().rate())
                    .floor();
            const OTIO_NS::RationalTime readBehindDivided(
                thread.cacheOptions.readBehind.value() /
                    static_cast<double>(1 + thread.compare.size()),
                thread.cacheOptions.readBehind.rate());
            const OTIO_NS::RationalTime readBehindRescaled =
                readBehindDivided.rescaled_to(timeRange.duration().rate())
                    .floor();
            OTIO_NS::TimeRange videoRange = time::invalidTimeRange;
            switch (thread.cacheDirection)
            {
            case CacheDirection::Forward:
                videoRange =
                    OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                        thread.currentTime - readBehindRescaled,
                        thread.currentTime + readAheadRescaled);
                break;
            case CacheDirection::Reverse:
                videoRange =
                    OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                        thread.currentTime - readAheadRescaled,
                        thread.currentTime + readBehindRescaled);
                break;
            default:
                break;
            }
            // std::cout << "------------- " << thread.currentTime << " "
            //           << thread.cacheDirection << std::endl;
            // std::cout << "in out range: " << thread.inOutRange << std::endl;
            // std::cout << "video range: " << videoRange << std::endl;
            auto videoRanges = timeline::loopCache(
                videoRange, thread.inOutRange, thread.cacheDirection);
            videoRanges.insert(
                videoRanges.begin(),
                OTIO_NS::TimeRange(
                    thread.currentTime,
                    OTIO_NS::RationalTime(1.0, thread.currentTime.rate())));

            //! If we are at the start either playing backwards or stopping,
            //! we need to loop the cache read behind to the end (for looping).
            if (mutex.playback != Playback::Forward &&
                loop->get() == Loop::Loop && videoRanges.size() > 1 &&
                videoRanges[1].start_time() == thread.inOutRange.start_time())
            {
                const OTIO_NS::RationalTime end =
                    thread.inOutRange.end_time_inclusive();
                // Never reach before the start of the in/out range (short
                // clips, or a read behind larger than the clip).
                const OTIO_NS::RationalTime start = std::max(
                    end - readBehindRescaled, thread.inOutRange.start_time());
                videoRanges.push_back(
                    OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                        start, end));
            }

            // Reverse is left as loopCache() returns it: movie files depend
            // on that request order.
            if (CacheDirection::Forward == thread.cacheDirection)
            {
                // Order the ranges as the frames will be needed: the current
                // frame, then ahead of it (wrapping at the in/out points), and
                // only then behind it, in order of time.
                const double rate = timeRange.duration().rate();
                const OTIO_NS::RationalTime inc(1.0, rate);
                const double length =
                    thread.inOutRange.duration().rescaled_to(rate).value();
                const double current =
                    thread.currentTime.rescaled_to(rate).value();
                std::vector<std::pair<double, OTIO_NS::RationalTime> > times;
                for (const auto& range : videoRanges)
                {
                    for (auto time = range.start_time();
                         time <= range.end_time_inclusive();
                         time += inc)
                    {
                        double d = time.rescaled_to(rate).value() - current;
                        if (d < 0.0 && length > 0.0)
                        {
                            d += length;
                        }
                        // Past the read ahead, so it is a read behind frame.
                        if (d < 0.0 || d > readAheadRescaled.value())
                        {
                            d = 1.0e12 + d;
                        }
                        times.push_back(std::make_pair(d, time));
                    }
                }
                std::stable_sort(
                    times.begin(), times.end(),
                    [](const auto& a, const auto& b)
                    { return a.first < b.first; });

                // Join consecutive frames back into ranges, after the current
                // frame, which stays first.
                std::vector<OTIO_NS::TimeRange> ordered = { videoRanges[0] };
                double first = 0.0;
                double last = 0.0;
                bool open = false;
                const auto close = [&]
                {
                    ordered.push_back(
                        OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                            OTIO_NS::RationalTime(first, rate),
                            OTIO_NS::RationalTime(last, rate)));
                };
                for (const auto& i : times)
                {
                    const double t = i.second.rescaled_to(rate).value();
                    if (open && t == last)
                    {
                        continue;
                    }
                    if (open && t == last + 1.0)
                    {
                        last = t;
                        continue;
                    }
                    if (open)
                    {
                        close();
                    }
                    first = last = t;
                    open = true;
                }
                if (open)
                {
                    close();
                }
                videoRanges = ordered;
            }

            // for (const auto& i : videoRanges)
            // {
            //    std::cout << "\tvideo ranges: " << i << std::endl;
            // }

            // Get the audio ranges to be cached.
            const OTIO_NS::RationalTime audioOffsetTime =
                OTIO_NS::RationalTime(thread.audioOffset, 1.0)
                    .rescaled_to(timeRange.duration().rate());
            // std::cout << "audio offset: " << audioOffsetTime << std::endl;
            const OTIO_NS::RationalTime audioOffsetAhead =
                OTIO_NS::RationalTime(
                    audioOffsetTime.value() < 0.0
                        ? -audioOffsetTime
                        : OTIO_NS::RationalTime(0.0, timeRange.duration().rate()))
                    .round();
            const OTIO_NS::RationalTime audioOffsetBehind =
                OTIO_NS::RationalTime(
                    audioOffsetTime.value() > 0.0
                        ? audioOffsetTime
                        : OTIO_NS::RationalTime(0.0, timeRange.duration().rate()))
                    .round();
            // std::cout << "audio offset ahead: " << audioOffsetAhead <<
            // std::endl; std::cout << "audio offset behind: " <<
            // audioOffsetBehind << std::endl;
            OTIO_NS::TimeRange audioRange = time::invalidTimeRange;
            switch (thread.cacheDirection)
            {
            case CacheDirection::Forward:
                audioRange =
                    OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                        thread.currentTime - readBehindRescaled -
                            audioOffsetBehind,
                        thread.currentTime + readAheadRescaled +
                            audioOffsetAhead);
                break;
            case CacheDirection::Reverse:
                audioRange =
                    OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                        thread.currentTime - readAheadRescaled -
                            audioOffsetAhead,
                        thread.currentTime + readBehindRescaled +
                            audioOffsetBehind);
                break;
            default:
                break;
            }
            // std::cout << "audio range: " << audioRange << std::endl;
            const OTIO_NS::TimeRange inOutAudioRange =
                OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                    thread.inOutRange.start_time() - audioOffsetBehind,
                    thread.inOutRange.end_time_inclusive() + audioOffsetAhead)
                    .clamped(timeRange);
            // std::cout << "in out audio range: " << inOutAudioRange <<
            // std::endl;
            const auto audioRanges = timeline::loopCache(
                audioRange, inOutAudioRange, thread.cacheDirection);

            // Remove old video from the cache.
            auto videoCacheIt = thread.videoCache.begin();
            while (videoCacheIt != thread.videoCache.end())
            {
                const OTIO_NS::RationalTime t = videoCacheIt->first;
                const auto j = std::find_if(
                    videoRanges.begin(), videoRanges.end(),
                    [t](const OTIO_NS::TimeRange& value)
                    { return value.contains(t); });
                if (j == videoRanges.end())
                {
                    videoCacheIt = thread.videoCache.erase(videoCacheIt);
                }
                else
                {
                    ++videoCacheIt;
                }
            }

            // Remove old audio from the cache.
            {
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                auto audioCacheIt = audioMutex.cache.begin();
                while (audioCacheIt != audioMutex.cache.end())
                {
                    const OTIO_NS::TimeRange cacheRange(
                        OTIO_NS::RationalTime(
                            timeRange.start_time().rescaled_to(1.0).value() +
                                audioCacheIt->first,
                            1.0),
                        OTIO_NS::RationalTime(1.0, 1.0));
                    const auto j = std::find_if(
                        audioRanges.begin(), audioRanges.end(),
                        [cacheRange](const OTIO_NS::TimeRange& value)
                        { return cacheRange.intersects(value); });
                    if (j == audioRanges.end())
                    {
                        audioCacheIt = audioMutex.cache.erase(audioCacheIt);
                    }
                    else
                    {
                        ++audioCacheIt;
                    }
                }
            }

            // Get uncached video. videoRanges is already in request order.
            if (!thread.ioInfo.video.empty())
            {
                const OTIO_NS::RationalTime inc(
                    1.0, timeRange.duration().rate());
                // With nothing cached (a new timeline, or a jump elsewhere),
                // ask only for the current frame, which is videoRanges[0], so
                // that it is not decoded alongside others. The rest follow
                // once it is in the cache.
                const size_t count = thread.videoCache.empty() ?
                                     1 :
                                     videoRanges.size();
                for (size_t r = 0; r < count; ++r)
                {
                    const auto& range = videoRanges[r];
                    if (CacheDirection::Reverse == thread.cacheDirection)
                    {
                        reverseRequests(
                            range.end_time_inclusive(), range.start_time(), inc);
                    }
                    else
                    {
                        forwardRequests(
                            range.start_time(), range.end_time_inclusive(), inc);
                    }
                }
            }

            // Get uncached audio.
            if (thread.ioInfo.audio.isValid())
            {
                std::set<int64_t> seconds;
                for (const auto& range : audioRanges)
                {
                    const int64_t start =
                        range.start_time().rescaled_to(1.0).value() -
                        timeRange.start_time().rescaled_to(1.0).value();
                    const int64_t end =
                        start + range.duration().rescaled_to(1.0).value();
                    for (int64_t time = start; time <= end; ++time)
                    {
                        seconds.insert(time);
                    }
                }
                std::map<int64_t, double> requests;
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    for (int64_t s : seconds)
                    {
                        const auto i = audioMutex.cache.find(s);
                        if (i == audioMutex.cache.end())
                        {
                            const auto j = thread.audioRequests.find(s);
                            if (j == thread.audioRequests.end())
                            {
                                requests[s] = timeRange.start_time()
                                                  .rescaled_to(1.0)
                                                  .value() +
                                              s;
                            }
                        }
                    }
                }
                switch (thread.cacheDirection)
                {
                case CacheDirection::Forward:
                    for (auto i = requests.begin(); i != requests.end(); ++i)
                    {
                        thread.audioRequests[i->first] =
                            timeline->getAudio(i->second, thread.ioOptions);
                    }
                    break;
                case CacheDirection::Reverse:
                    for (auto i = requests.rbegin(); i != requests.rend(); ++i)
                    {
                        thread.audioRequests[i->first] =
                            timeline->getAudio(i->second, thread.ioOptions);
                    }
                    break;
                default:
                    break;
                }
                /*if (!requests.empty())
                {
                    std::cout << "audio range: " << audioRange << std::endl;
                    std::cout << "audio request:";
                    for (auto i : requests)
                    {
                        std::cout << " " << i;
                    }
                    std::cout << std::endl;
                }*/
            }

            finishedVideoRequests();
            finishedAudioRequests();

            // Update cached frames.
            const auto now = std::chrono::steady_clock::now();
            const std::chrono::duration<float> diff = now - thread.cacheTimer;
            if (diff.count() > .5F)
            {
                thread.cacheTimer = now;

                const size_t videoCacheMax = getVideoCacheMax();
                const size_t audioCacheMax = getAudioCacheMax();

                std::vector<OTIO_NS::RationalTime> videoCacheFrames;
                for (const auto& i : thread.videoCache)
                {
                    videoCacheFrames.push_back(i.first);
                }
                const float videoCachePercentage =
                    videoCacheFrames.size() /
                    static_cast<float>(
                        readAheadDivided
                            .rescaled_to(timeRange.duration().rate())
                            .value() +
                        readBehindDivided
                            .rescaled_to(timeRange.duration().rate())
                            .value()) *
                    100.F;
                std::vector<int64_t> audioCacheKeys;
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    for (const auto& i : audioMutex.cache)
                    {
                        audioCacheKeys.push_back(i.first);
                    }
                }
                std::vector<OTIO_NS::RationalTime> audioCacheFrames;
                for (const auto& key : audioCacheKeys)
                {
                    audioCacheFrames.push_back(OTIO_NS::RationalTime(key, 1.0));
                }
                const float audioCachePercentage = audioCacheMax > 0 ?
                                                   (audioCacheKeys.size() / static_cast<float>(audioCacheMax) * 100.F) :
                                                   0.F;

                auto cachedVideoRanges = toRanges(videoCacheFrames);
                auto cachedAudioRanges = toRanges(audioCacheFrames);
                for (auto& i : cachedAudioRanges)
                {
                    i = OTIO_NS::TimeRange(
                        i.start_time()
                            .rescaled_to(timeRange.duration().rate())
                            .floor(),
                        i.duration()
                            .rescaled_to(timeRange.duration().rate())
                            .ceil());
                }
                {
                    std::unique_lock<std::mutex> lock(mutex.mutex);
                    mutex.cacheInfo.videoPercentage = videoCachePercentage;
                    mutex.cacheInfo.audioPercentage = audioCachePercentage;
                    mutex.cacheInfo.videoFrames = cachedVideoRanges;
                    mutex.cacheInfo.audioFrames = cachedAudioRanges;
                }
            }
        }

        void
        Player::Private::log(const std::shared_ptr<system::Context>& context)
        {
            const std::string id =
                string::Format("tl::timeline::Player {0}").arg(this);

            // Get mutex protected values.
            OTIO_NS::RationalTime currentTime = time::invalidTime;
            OTIO_NS::TimeRange timeRange = time::invalidTimeRange;
            OTIO_NS::TimeRange inOutRange = time::invalidTimeRange;
            io::Options ioOptions;
            PlayerCacheInfo cacheInfo;
            {
                std::unique_lock<std::mutex> lock(mutex.mutex);
                currentTime = mutex.currentTime;
                timeRange = mutex.timeRange;
                inOutRange = mutex.inOutRange;
                ioOptions = mutex.ioOptions;
                cacheInfo = mutex.cacheInfo;
            }
            size_t audioFrameCacheSize = 0;
            {
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                audioFrameCacheSize = audioMutex.cache.size();
            }

            // Create an array of characters to draw the timeline.
            const size_t lineLength = 80;
            std::string currentTimeDisplay(lineLength, '.');
            double n = (currentTime - timeRange.start_time()).value() /
                       timeRange.duration().value();
            size_t index = math::clamp(n, 0.0, 1.0) * (lineLength - 1);
            if (index < currentTimeDisplay.size())
            {
                currentTimeDisplay[index] = 'T';
            }

            // Create an array of characters to draw the cached video frames.
            std::string videoCacheFramesDisplay(lineLength, '.');
            for (const auto& i : cacheInfo.videoFrames)
            {
                n = (i.start_time() - timeRange.start_time()).value() /
                    timeRange.duration().value();
                const size_t t0 = math::clamp(n, 0.0, 1.0) * (lineLength - 1);
                n = (i.end_time_inclusive() - timeRange.start_time()).value() /
                    timeRange.duration().value();
                const size_t t1 = math::clamp(n, 0.0, 1.0) * (lineLength - 1);
                for (size_t j = t0; j <= t1; ++j)
                {
                    if (j < videoCacheFramesDisplay.size())
                    {
                        videoCacheFramesDisplay[j] = 'V';
                    }
                }
            }

            // Create an array of characters to draw the cached audio frames.
            std::string audioCacheFramesDisplay(lineLength, '.');
            for (const auto& i : cacheInfo.audioFrames)
            {
                double n = (i.start_time() - timeRange.start_time()).value() /
                           timeRange.duration().value();
                const size_t t0 = math::clamp(n, 0.0, 1.0) * (lineLength - 1);
                n = (i.end_time_inclusive() - timeRange.start_time()).value() /
                    timeRange.duration().value();
                const size_t t1 = math::clamp(n, 0.0, 1.0) * (lineLength - 1);
                for (size_t j = t0; j <= t1; ++j)
                {
                    if (j < audioCacheFramesDisplay.size())
                    {
                        audioCacheFramesDisplay[j] = 'A';
                    }
                }
            }

            std::vector<std::string> ioOptionStrings;
            for (const auto& i : ioOptions)
            {
                ioOptionStrings.push_back(
                    string::Format("{0}:{1}").arg(i.first).arg(i.second));
            }

            auto logSystem = context->getLogSystem();
            logSystem->print(
                id, string::Format(
                        "\n"
                        "    Path: {0}\n"
                        "    Current time: {1}\n"
                        "    In/out range: {2}\n"
                        "    I/O options: {3}\n"
                        "    Cache: {4} read ahead, {5} read behind\n"
                        "    Video: {6} requests, {7} cached\n"
                        "    Audio: {8} requests, {9} cached\n"
                        "    {10}\n"
                        "    {11}\n"
                        "    {12}\n"
                        "    (T=current time, V=cached video, A=cached audio)")
                        .arg(timeline->getPath().get())
                        .arg(currentTime)
                        .arg(inOutRange)
                        .arg(string::join(ioOptionStrings, ", "))
                        .arg(cacheOptions->get().readAhead)
                        .arg(cacheOptions->get().readBehind)
                        .arg(thread.videoRequests.size())
                        .arg(thread.videoCache.size())
                        .arg(thread.audioRequests.size())
                        .arg(audioFrameCacheSize)
                        .arg(currentTimeDisplay)
                        .arg(videoCacheFramesDisplay)
                        .arg(audioCacheFramesDisplay));
        }
    } // namespace timeline
} // namespace tl
