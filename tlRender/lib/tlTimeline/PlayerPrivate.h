// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#pragma once

#include <tlTimeline/Player.h>

#include <tlTimeline/Util.h>

#include <tlCore/AudioResample.h>
#include <tlCore/LRUCache.h>

#if defined(TLRENDER_AUDIO)
#    include <miniaudio/miniaudio.h>
#endif // TLRENDER_AUDIO

#include <atomic>
#include <mutex>
#include <thread>

namespace tl
{
    namespace timeline
    {
#if defined(TLRENDER_AUDIO)
        //! Uninitializes (which also stops) and frees a miniaudio device.
        struct MaDeviceDeleter
        {
            void operator()(ma_device* p) const
            {
                ma_device_uninit(p);
                delete p;
            }
        };
#endif // TLRENDER_AUDIO

        struct Player::Private
        {
            OTIO_NS::RationalTime loopPlayback(const OTIO_NS::RationalTime&);

            void reverseRequests(
                const OTIO_NS::RationalTime& start,
                const OTIO_NS::RationalTime& end, const OTIO_NS::RationalTime& inc);
            void forwardRequests(
                const OTIO_NS::RationalTime& start,
                const OTIO_NS::RationalTime& end, const OTIO_NS::RationalTime& inc,
                const bool clearFrame = false);
            void clearRequests();
            void clearCache();
            size_t getVideoCacheMax() const;
            size_t getAudioCacheMax() const;
            void cacheUpdate();
            void invalidateVideoCache(const std::vector<OTIO_NS::TimeRange>&);

            void finishedVideoRequests();
            void finishedAudioRequests();

            void resetAudioTime();

            // Recalculate timeRange from the main and compare timelines.
            // Call from the main thread after the main timeline or the
            // compare timelines have changed, then copy the result to
            // mutex.timeRange.
            void updateTimeRange();
#if defined(TLRENDER_AUDIO)
            //! miniaudio data callback (runs on the audio thread).
            static void maDataCallback(
                ma_device* device, void* outputBuffer,
                const void* inputBuffer, ma_uint32 frameCount);

            //! miniaudio notification callback (started, stopped, rerouted...).
            static void
            maNotificationCallback(const ma_device_notification* notification);
#endif // TLRENDER_AUDIO

            void log(const std::shared_ptr<system::Context>&);

            void setTimeRange(const OTIO_NS::TimeRange&);

            PlayerOptions playerOptions;
            std::shared_ptr<Timeline> timeline;
            io::Info ioInfo;

            // The time range of the player: the earliest start time and the
            // longest duration of the main timeline and the compare
            // timelines, at the main timeline's rate. Main thread only; the
            // player's thread uses its own copy in thread.timeRange.
            std::shared_ptr<observer::Value<OTIO_NS::TimeRange> > timeRange;

            std::shared_ptr<observer::Value<double> > speed;
            std::shared_ptr<observer::Value<Playback> > playback;
            std::shared_ptr<observer::Value<Loop> > loop;
            std::shared_ptr<observer::Value<OTIO_NS::RationalTime> > currentTime;
            std::shared_ptr<observer::Value<OTIO_NS::TimeRange> > inOutRange;
            std::shared_ptr<observer::List<std::shared_ptr<Timeline> > >
                compare;
            std::shared_ptr<observer::Value<CompareTimeMode> > compareTime;
            std::shared_ptr<observer::Value<io::Options> > ioOptions;
            std::shared_ptr<observer::Value<int> > videoLayer;
            std::shared_ptr<observer::List<int> > compareVideoLayers;
            std::shared_ptr<observer::List<VideoFrame> > currentVideoFrame;
            std::shared_ptr<observer::Value<float> > volume;
            std::shared_ptr<observer::Value<bool> > mute;
            std::shared_ptr<observer::List<int> > channelMute;
            std::shared_ptr<observer::Value<double> > audioOffset;
            std::shared_ptr<observer::List<AudioFrame> > currentAudioFrame;
            std::shared_ptr<observer::Value<PlayerCacheOptions> > cacheOptions;
            std::shared_ptr<observer::Value<PlayerCacheInfo> > cacheInfo;
            std::shared_ptr<observer::ValueObserver<bool> > timelineObserver;
            std::shared_ptr<observer::ListObserver<OTIO_NS::TimeRange> >
            framesFoundObserver;

            struct Mutex
            {
                Playback playback = Playback::Stop;
                OTIO_NS::RationalTime playbackStartTime = time::invalidTime;
                std::chrono::steady_clock::time_point playbackStartTimer;
                OTIO_NS::RationalTime currentTime = time::invalidTime;
                OTIO_NS::TimeRange timeRange = time::invalidTimeRange;
                OTIO_NS::TimeRange inOutRange = time::invalidTimeRange;
                std::vector<std::shared_ptr<Timeline> > compare;
                CompareTimeMode compareTime = CompareTimeMode::Relative;
                io::Options ioOptions;
                int videoLayer = 0;
                std::vector<int> compareVideoLayers;
                std::vector<VideoFrame> currentVideoFrame;
                double audioOffset = 0.0;
                std::vector<AudioFrame> currentAudioFrame;
                bool clearRequests = false;
                bool clearCache = false;
                CacheDirection cacheDirection = CacheDirection::Forward;
                PlayerCacheOptions cacheOptions;
                PlayerCacheInfo cacheInfo;
                // Composed time ranges the timeline reported as found since
                // the last time this was drained, written under this mutex by
                // the framesFoundObserver callback (main thread) and drained
                // by the player's own thread each loop.
                std::vector<OTIO_NS::TimeRange> framesFound;
                io::Info ioInfo;

                std::mutex mutex;
            };
            Mutex mutex;

            // Held by the player thread for each pass of its loop (not while
            // it sleeps), and by Player::setTimeline() while the timeline is
            // replaced. Lock it before mutex or audioMutex, never after.
            std::mutex iterationMutex;
            // Set while setTimeline() wants iterationMutex, so that a busy
            // player thread cannot keep taking it first.
            std::atomic<bool> timelineChanging{false};

            struct AudioMutex
            {
                double speed = 0.0;
                float volume = 1.F;
                bool mute = false;
                std::vector<int> channelMute;
                std::chrono::steady_clock::time_point muteTimeout;
                std::map<int64_t, AudioFrame> cache;
                // The main timeline's audio format and time range. These are
                // what the audio callback reads; it must not touch
                // Private::ioInfo or the Timeline directly, since both are
                // rewritten by Player::setTimeline() on the main thread.
                io::Info ioInfo;
                OTIO_NS::TimeRange timeRange = time::invalidTimeRange;

                bool reset = false;
                std::mutex mutex;
            };
            AudioMutex audioMutex;

            struct Thread
            {
                Playback playback = Playback::Stop;
                OTIO_NS::RationalTime currentTime = time::invalidTime;
                OTIO_NS::TimeRange timeRange = time::invalidTimeRange;
                OTIO_NS::TimeRange inOutRange = time::invalidTimeRange;
                std::vector<std::shared_ptr<Timeline> > compare;
                CompareTimeMode compareTime = CompareTimeMode::Relative;
                io::Options ioOptions;
                int videoLayer = 0;
                std::vector<int> compareVideoLayers;
                double audioOffset = 0.0;
                CacheDirection cacheDirection = CacheDirection::Forward;
                PlayerCacheOptions cacheOptions;

                std::map<OTIO_NS::RationalTime, std::vector<VideoRequest> >
                    videoRequests;
                std::map<OTIO_NS::RationalTime, std::vector<VideoFrame> >
                    videoCache;
#if defined(TLRENDER_AUDIO)
                // The context is shared with audio::System. Holding a
                // reference keeps it alive for as long as the device exists
                // (declared first so it is destroyed last).
                std::shared_ptr<ma_context> maContext;
                std::unique_ptr<ma_device, MaDeviceDeleter> maDevice;
#endif // TLRENDER_AUDIO
                // True while the audio device is started. Written by the
                // player thread and the miniaudio notification callback, read
                // by the main thread.
                std::atomic<bool> audioStarted{false};
                // Number of frames sent to the audio device. miniaudio has no
                // stream time, so this replaces RtAudio's getStreamTime().
                std::atomic<uint64_t> streamFrames{0};
                std::map<int64_t, AudioRequest> audioRequests;
                std::chrono::steady_clock::time_point cacheTimer;
                std::chrono::steady_clock::time_point logTimer;
                io::Info ioInfo;
                std::atomic<bool> running;
                std::thread thread;
            };
            Thread thread;

            struct AudioThread
            {
                audio::Info info;
                std::shared_ptr<audio::AudioResample> resample;
                std::list<std::shared_ptr<audio::Audio> > buffer;
                std::shared_ptr<audio::Audio> silence;
                size_t rtAudioCurrentFrame = 0;
                size_t backwardsSamples = std::numeric_limits<size_t>::max();
            };
            AudioThread audioThread;
        };
    } // namespace timeline
} // namespace tl
