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

            using Ranges = std::vector<OTIO_NS::TimeRange>;

            OTIO_NS::TimeRange inclusive(
                const OTIO_NS::RationalTime& start,
                const OTIO_NS::RationalTime& end)
            {
                return OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                    start, end);
            }

            bool contains(const Ranges& ranges, const OTIO_NS::RationalTime& time)
            {
                return std::any_of(
                    ranges.begin(), ranges.end(),
                    [&time](const OTIO_NS::TimeRange& range)
                    { return range.contains(time); });
            }

            //! Order ranges for forward caching: from the current time to the
            //! end, then whatever is before the current time, in time order.
            Ranges forwardOrder(
                const Ranges& ranges, const OTIO_NS::RationalTime& current)
            {
                const OTIO_NS::RationalTime one(1.0, current.rate());

                // Split the range that straddles the current time.
                Ranges split;
                for (const auto& range : ranges)
                {
                    if (range.start_time() < current &&
                        range.end_time_inclusive() >= current)
                    {
                        split.push_back(
                            inclusive(range.start_time(), current - one));
                        split.push_back(
                            inclusive(current, range.end_time_inclusive()));
                    }
                    else
                    {
                        split.push_back(range);
                    }
                }

                std::stable_sort(
                    split.begin(), split.end(),
                    [&current](
                        const OTIO_NS::TimeRange& a, const OTIO_NS::TimeRange& b)
                    {
                        const bool aBefore = a.start_time() < current;
                        const bool bBefore = b.start_time() < current;
                        return aBefore != bBefore ?
                            bBefore :
                            a.start_time() < b.start_time();
                    });

                // Join ranges that touch or overlap.
                Ranges out;
                for (const auto& range : split)
                {
                    if (!out.empty() &&
                        range.start_time() >= out.back().start_time() &&
                        range.start_time() <= out.back().end_time_exclusive())
                    {
                        out.back() = inclusive(
                            out.back().start_time(),
                            std::max(
                                out.back().end_time_inclusive(),
                                range.end_time_inclusive()));
                    }
                    else
                    {
                        out.push_back(range);
                    }
                }
                return out;
            }

            //! Draw ranges into a line of characters, for logging.
            std::string drawRanges(
                const Ranges& ranges, const OTIO_NS::TimeRange& timeRange,
                char c)
            {
                std::string out(80, '.');
                const auto index = [&](const OTIO_NS::RationalTime& time)
                {
                    const double n = (time - timeRange.start_time()).value() /
                                     timeRange.duration().value();
                    return static_cast<size_t>(
                        math::clamp(n, 0.0, 1.0) * (out.size() - 1));
                };
                for (const auto& range : ranges)
                {
                    for (size_t i = index(range.start_time());
                         i <= index(range.end_time_inclusive());
                         ++i)
                    {
                        out[i] = c;
                    }
                }
                return out;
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

        void Player::Private::invalidateVideoCache(const Ranges& ranges)
        {
            const OTIO_NS::RationalTime inc(
                1.0, timeline->getTimeRange().duration().rate());
            for (const auto& range : ranges)
            {
                for (auto time = range.start_time();
                     time < range.end_time_exclusive();
                     time += inc)
                {
                    // Only read again what was standing in for a missing
                    // frame: the composed times can be off by a frame at the
                    // edges of a range.
                    const auto i = thread.videoCache.find(time);
                    if (i == thread.videoCache.end())
                    {
                        continue;
                    }
                    bool missing = false;
                    for (const auto& frame : i->second)
                    {
                        for (const auto& layer : frame.layers)
                        {
                            missing |= static_cast<bool>(layer.missing);
                        }
                    }
                    if (missing)
                    {
                        thread.videoCache.erase(i);
                        forwardRequests(time, time, inc, true);
                    }
                }
            }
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

        void Player::Private::forwardRequests(
            const OTIO_NS::RationalTime& start, const OTIO_NS::RationalTime& end,
            const OTIO_NS::RationalTime& inc, const bool clearFrame)
        {
            const OTIO_NS::TimeRange& timeRange = timeline->getTimeRange();
            for (OTIO_NS::RationalTime time = start; time <= end; time += inc)
            {
                if (thread.videoCache.find(time) != thread.videoCache.end() ||
                    thread.videoRequests.find(time) != thread.videoRequests.end())
                {
                    continue;
                }
                auto& request = thread.videoRequests[time];
                io::Options options = thread.ioOptions;
                options["Layer"] = string::Format("{0}").arg(thread.videoLayer);
                if (clearFrame)
                {
                    options["ClearFrame"] = "1";
                }
                request.push_back(timeline->getVideo(time, options));
                for (size_t i = 0; i < thread.compare.size(); ++i)
                {
                    options["Layer"] = string::Format("{0}").arg(
                        i < thread.compareVideoLayers.size() ?
                        thread.compareVideoLayers[i] :
                        thread.videoLayer);
                    request.push_back(thread.compare[i]->getVideo(
                        timeline::getCompareTime(
                            time, timeRange, thread.compare[i]->getTimeRange(),
                            thread.compareTime),
                        options));
                }
            }
        }

        bool Player::Private::finishedVideoRequests()
        {
            bool out = false;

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
                    out = true;
                }
                else
                {
                    ++videoRequestsIt;
                }
            }
            return out;
        }


        bool Player::Private::finishedAudioRequests()
        {
            bool out = false;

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
                    out = true;
                }
                else
                {
                    ++audioRequestsIt;
                }
            }
            return out;
        }

        bool Player::Private::cacheUpdate()
        {
            bool out = false;

            const OTIO_NS::TimeRange& timeRange = timeline->getTimeRange();
            const double rate = timeRange.duration().rate();
            const bool forward =
                CacheDirection::Forward == thread.cacheDirection;
            const OTIO_NS::RationalTime& current = thread.currentTime;

            // The read ahead and behind are shared with compared timelines.
            const double share = 1.0 + thread.compare.size();
            const auto perTimeline = [share, rate](
                const OTIO_NS::RationalTime& value)
            {
                return OTIO_NS::RationalTime(value.value() / share, value.rate())
                    .rescaled_to(rate);
            };
            const OTIO_NS::RationalTime ahead =
                perTimeline(thread.cacheOptions.readAhead);
            const OTIO_NS::RationalTime behind =
                perTimeline(thread.cacheOptions.readBehind);
            const OTIO_NS::RationalTime before =
                (forward ? behind : ahead).floor();
            const OTIO_NS::RationalTime after =
                (forward ? ahead : behind).floor();

            // Video ranges, in request order, with the current frame first.
            Ranges videoRanges = timeline::loopCache(
                inclusive(current - before, current + after),
                thread.inOutRange, thread.cacheDirection);

            // Unless playing forwards, also keep the end of a loop ready.
            if (thread.playback != Playback::Forward &&
                loop->get() == Loop::Loop && !videoRanges.empty() &&
                videoRanges[0].start_time() == thread.inOutRange.start_time())
            {
                const auto end = thread.inOutRange.end_time_inclusive();
                videoRanges.push_back(inclusive(
                    std::max(
                        end - behind.floor(), thread.inOutRange.start_time()),
                    end));
            }

            // Reverse is left as loopCache() returns it: movie files depend
            // on that request order.
            if (forward)
            {
                videoRanges = forwardOrder(videoRanges, current);
            }
            videoRanges.insert(
                videoRanges.begin(),
                OTIO_NS::TimeRange(
                    current, OTIO_NS::RationalTime(1.0, current.rate())));

            // for (const auto& i : videoRanges)
            // {
            //    std::cout << "\tvideo ranges: " << i << std::endl;
            // }

            // Audio ranges, widened by the audio offset.
            const OTIO_NS::RationalTime offset =
                OTIO_NS::RationalTime(thread.audioOffset, 1.0).rescaled_to(rate);
            const OTIO_NS::RationalTime zero(0.0, rate);
            const OTIO_NS::RationalTime offsetAhead =
                (offset.value() < 0.0 ? -offset : zero).round();
            const OTIO_NS::RationalTime offsetBehind =
                (offset.value() > 0.0 ? offset : zero).round();
            const auto audioRanges = timeline::loopCache(
                inclusive(
                    current - before - (forward ? offsetBehind : offsetAhead),
                    current + after + (forward ? offsetAhead : offsetBehind)),
                inclusive(
                    thread.inOutRange.start_time() - offsetBehind,
                    thread.inOutRange.end_time_inclusive() + offsetAhead)
                    .clamped(timeRange),
                thread.cacheDirection);

            // Remove video that is no longer wanted.
            for (auto i = thread.videoCache.begin();
                 i != thread.videoCache.end();)
            {
                i = contains(videoRanges, i->first) ?
                    std::next(i) :
                    thread.videoCache.erase(i);
            }

            // Request video. With nothing cached (a new timeline, or a jump
            // elsewhere), ask only for the current frame, so that it is not
            // decoded alongside others.
            if (!thread.ioInfo.video.empty())
            {
                const OTIO_NS::RationalTime inc(1.0, rate);
                const size_t count =
                    thread.videoCache.empty() ? 1 : videoRanges.size();
                for (size_t r = 0; r < count; ++r)
                {
                    const auto& range = videoRanges[r];
                    if (forward)
                    {
                        forwardRequests(
                            range.start_time(), range.end_time_inclusive(), inc);
                    }
                    else
                    {
                        for (auto time = range.end_time_inclusive();
                             time >= range.start_time();
                             time -= inc)
                        {
                            forwardRequests(time, time, inc);
                        }
                    }
                }
            }

            // Remove old audio, and find the seconds still to be requested.
            const double audioStart =
                timeRange.start_time().rescaled_to(1.0).value();
            std::set<int64_t> seconds;
            {
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                for (auto i = audioMutex.cache.begin();
                     i != audioMutex.cache.end();)
                {
                    const OTIO_NS::TimeRange second(
                        OTIO_NS::RationalTime(audioStart + i->first, 1.0),
                        OTIO_NS::RationalTime(1.0, 1.0));
                    const bool wanted = std::any_of(
                        audioRanges.begin(), audioRanges.end(),
                        [&second](const OTIO_NS::TimeRange& range)
                        { return second.intersects(range); });
                    i = wanted ? std::next(i) : audioMutex.cache.erase(i);
                }
                if (thread.ioInfo.audio.isValid())
                {
                    for (const auto& range : audioRanges)
                    {
                        const int64_t start =
                            range.start_time().rescaled_to(1.0).value() -
                            audioStart;
                        const int64_t end =
                            start + range.duration().rescaled_to(1.0).value();
                        for (int64_t s = start; s <= end; ++s)
                        {
                            if (!audioMutex.cache.count(s) &&
                                !thread.audioRequests.count(s))
                            {
                                seconds.insert(s);
                            }
                        }
                    }
                }
            }
            const auto requestAudio = [this, audioStart](int64_t s)
            {
                thread.audioRequests[s] =
                    timeline->getAudio(audioStart + s, thread.ioOptions);
            };
            if (forward)
            {
                std::for_each(seconds.begin(), seconds.end(), requestAudio);
            }
            else
            {
                std::for_each(seconds.rbegin(), seconds.rend(), requestAudio);
            }

            out |= finishedVideoRequests();
            out |= finishedAudioRequests();

            // Report what is cached, twice a second.
            const auto now = std::chrono::steady_clock::now();
            const std::chrono::duration<float> diff = now - thread.cacheTimer;
            if (diff.count() <= .5F)
            {
                return out;
            }
            thread.cacheTimer = now;

            std::vector<OTIO_NS::RationalTime> videoFrames;
            for (const auto& i : thread.videoCache)
            {
                videoFrames.push_back(i.first);
            }
            std::vector<OTIO_NS::RationalTime> audioFrames;
            {
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                for (const auto& i : audioMutex.cache)
                {
                    audioFrames.push_back(OTIO_NS::RationalTime(i.first, 1.0));
                }
            }
            const float videoPercentage =
                videoFrames.size() /
                static_cast<float>(ahead.value() + behind.value()) * 100.F;
            const size_t audioMax = getAudioCacheMax();
            const float audioPercentage = audioMax > 0 ?
                audioFrames.size() / static_cast<float>(audioMax) * 100.F :
                0.F;

            auto cachedVideo = toRanges(videoFrames);
            auto cachedAudio = toRanges(audioFrames);
            for (auto& i : cachedAudio)
            {
                i = OTIO_NS::TimeRange(
                    i.start_time().rescaled_to(rate).floor(),
                    i.duration().rescaled_to(rate).ceil());
            }

            std::unique_lock<std::mutex> lock(mutex.mutex);
            mutex.cacheInfo.videoPercentage = videoPercentage;
            mutex.cacheInfo.audioPercentage = audioPercentage;
            mutex.cacheInfo.videoFrames = cachedVideo;
            mutex.cacheInfo.audioFrames = cachedAudio;

            return out;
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

            // Draw the timeline, and what is cached.
            const std::string currentTimeDisplay = drawRanges(
                { OTIO_NS::TimeRange(
                      currentTime,
                      OTIO_NS::RationalTime(1.0, currentTime.rate())) },
                timeRange, 'T');
            const std::string videoCacheFramesDisplay =
                drawRanges(cacheInfo.videoFrames, timeRange, 'V');
            const std::string audioCacheFramesDisplay =
                drawRanges(cacheInfo.audioFrames, timeRange, 'A');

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
