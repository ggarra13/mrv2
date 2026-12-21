// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#pragma once

#include <tlTimeline/Timeline.h>

#include <tlIO/Cache.h>
#include <tlIO/Plugin.h>
#include <tlIO/SeqWatch.h>

#include <tlCore/LRUCache.h>

#include <opentimelineio/clip.h>

#include <atomic>
#include <chrono>
#include <list>
#include <mutex>
#include <thread>

namespace tl
{
    namespace timeline
    {
        class ZipReader;

        //! An absolute form of a file name, for comparing paths.
        std::string absoluteFileName(const std::string&);

        //! An absolute, normalized form of a media path, used only to compare
        //! paths that name the same file in different ways.
        std::string normalMediaPath(const file::Path&);

        //! Fix sequence rates that have 0 or less than 0 to use 24 instead.
        void fixSeqRates(OTIO_NS::Timeline* otioTimeline);

        //! Get the OTIO spatial coordinates of a media reference. These are
        //! optional; media without them is laid out from the image size.
        //! The coordinates are returned as authored, in the OTIO coordinate
        //! system: unit-less and Y-up.
        std::optional<math::Box2f> getMediaReferenceBounds(
            const OTIO_NS::MediaReference* otioMediaReference);

        //! Get a clip's box within the timeline canvas.
        std::optional<math::Box2f> getCanvasBox(
            const std::optional<math::Box2f>& clipBounds,
            Spatial spatial,
            const math::Size2i& normalizeSize,
            double scale,
            const math::Vector2f& offset);

        //! Resolve which media reference a clip should be read from.
        //!
        //! A key set for the clip alone takes precedence over the timeline
        //! wide key. Clips that do not have the requested key fall back to the
        //! default media key, and then to the media reference OTIO has active.
        OTIO_NS::MediaReference* resolveMediaReference(
            const OTIO_NS::Clip* otioClip,
            const std::string& key,
            const std::map<const OTIO_NS::Clip*, std::string>& clipKeys);

        struct Timeline::Private
        {
            std::weak_ptr<system::Context> context;
            std::weak_ptr<log::System> logSystem;
            //! What the log calls this timeline.
            //!
            //! Counted rather than the address, which the allocator hands out
            //! again: two timelines in one session can print the same pointer,
            //! and the log then says one of them was destroyed twice.
            size_t logId = 0;
            std::shared_ptr<file::FileIO> fileIO;
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline;

            void tick();

            std::shared_ptr<audio::Audio> padAudioToOneSecond(
                const std::shared_ptr<audio::Audio>&, double seconds,
                const OTIO_NS::TimeRange&);

            // OTIO works out an item's range in its track by summing the
            // duration of every preceding sibling, and _requests() asks each
            // track child for its range on every request to find the one
            // covering the requested time. Left to OTIO that is quadratic in
            // the number of clips: 20,000 clips took nine seconds to reach
            // the first frame and 100,000 never got there. Built by
            // indexTimeline() in a single pass per track; the OTIO timeline
            // is never written, so this can be read without locking.
            std::map<const OTIO_NS::Composable*, OTIO_NS::TimeRange> trimmedRangeInParent;
            // The items of each track in time order. Only one item can cover a
            // given time, but _requests() used to walk and cast every child of
            // every track to find it, which kept a hundred thousand clips from
            // reaching the first frame even once the ranges above were cached.
            struct TrackItem
            {
                OTIO_NS::Item* item = nullptr;
                OTIO_NS::TimeRange range;
            };
            std::map<const OTIO_NS::Track*, std::vector<TrackItem> > trackItems;
            // Rebuilds trimmedRangeInParent, trackItems, mediaByPath and
            // mediaByNormalPath from otioTimeline. Called once from _init(),
            // and again from setTimeline() every time otioTimeline is
            // replaced -- otherwise these would go on pointing at the
            // composables and media references of the timeline that was
            // just released. Only safe to call with the request thread and
            // read pool stopped, since trimmedRangeInParent/trackItems are
            // read without locking elsewhere on the assumption that they
            // never change out from under a reader.
            void indexTimeline();
            // The bundle stays open so that a media reference's byte ranges can
            // be worked out when it is first read. Doing it for every reference
            // at open meant generating a file name, decoding it as a URL and
            // parsing it as a path for all 25,000 frames of a bundle before
            // anything could be shown.
            std::shared_ptr<ZipReader> zipReader;
            std::set<const OTIO_NS::MediaReference*> bundleMediaReferences;
            // Always the inner of the two locks: creating a reader holds
            // readCacheMutex and then asks getMemoryRead()/mediaUnavailable()
            // where the media lives. Nothing guarded here may reach back for
            // readCacheMutex.
            std::mutex memFilesMutex;
            std::map<const OTIO_NS::MediaReference*,
                     std::shared_ptr<std::vector<file::MemoryRead> > > memFiles;
            std::shared_ptr<observer::Value<bool> > timelineChanges;
            // Media references named by a bundle but not found inside it. They
            // are not read from their path, since a bundle is meant to be self
            // contained and quietly reading a file from somewhere else would be
            // misleading; reading one of these fails instead. Filled in while
            // the timeline is read and only read afterwards.
            std::set<const OTIO_NS::MediaReference*> unavailableMediaReferences
            ;
            // Guarded by memFilesMutex once the timeline is running, since a
            // reference can also turn out to be unavailable when its byte
            // ranges are worked out on first read.
            bool mediaUnavailable(const OTIO_NS::MediaReference*);

            // Where a media reference's files live inside the bundle, worked
            // out on first use. Shared rather than copied: inside a bundle a
            // sequence reference carries a byte range per frame, and a long one
            // is not a vector to hand out by value.
            std::shared_ptr<std::vector<file::MemoryRead> > getMem(
                const OTIO_NS::MediaReference*);

            // Look up the reader or decoder for a media reference, creating one
            // on a miss. The three caches differ only in what they hold and how
            // an entry is made; the availability checks either side of
            // resolving the byte ranges, the key and the lock are the same for
            // all of them, and were easy to get subtly wrong three times over.
            template<typename T>
            std::shared_ptr<T> getCached(
                memory::LRUCache<std::string, std::shared_ptr<T> >&,
                const OTIO_NS::MediaReference*,
                const io::Options&,
                const std::function<std::shared_ptr<T>(
                const std::shared_ptr<system::Context>&,
                const file::Path&,
                const std::vector<file::MemoryRead>&,
                const io::Options&)>&);

            file::Path path;
            file::Path audioPath;
            Options options;
            // Held while a caller drives an unthreaded timeline. _requests()
            // mutates the thread-owned lists without locking, on the assumption
            // that one thread runs it; without a thread that is whichever
            // caller is in getVideo()/getAudio(), and the thumbnail system
            // has three.
            std::mutex driverMutex;
            // Guards the three caches below, and mediaByPath/mediaByNormalPath
            // further down. They were owned by the request thread, but a
            // timeline opened without one is read by whichever thread drives
            // it, and the thumbnail system drives one from three.
            //
            // Always the outer of the two locks; see memFilesMutex.
            std::mutex readCacheMutex;
            // Video and audio are read by separate readers, cached separately
            // so that a reference read for only one of them -- a silent plate,
            // a bundle's .wav -- costs only that one.
            memory::LRUCache<std::string, std::shared_ptr<io::IVideoRead> > videoReadCache;
            memory::LRUCache<std::string, std::shared_ptr<io::IAudioRead> > audioReadCache;
            // Sequences, which unlike the read caches hold no thread and no
            // queue: a decoder is stateless, so what is cached here is only
            // where each frame lives. Evicting one costs nothing, which is
            // why this holds far more entries than the read caches can afford
            // to.
            memory::LRUCache<std::string, std::shared_ptr<io::SeqDecode> > seqCache;

            // Errors observed while building frames (broken promises caught
            // in videoFrame()/audioFrame()). Owned by the request thread.
            size_t frameErrorCount = 0;
            std::string frameError;
            // High water mark of the reader error total, so the count stays
            // monotonic when readers are evicted from the cache. Owned by
            // the request thread.
            size_t readErrorMax = 0;
            // Media by resolved path, built by indexTimeline(). Resolving a
            // path means decoding a URL and parsing it, so doing it per
            // lookup made every thumbnail request walk the whole timeline.
            // Unlike trimmedRangeInParent/trackItems above, this is read
            // from _findMedia() by whichever thread calls readMedia()/
            // readMediaAudio() -- not just the request thread -- so
            // indexTimeline() rebuilds it under readCacheMutex and
            // _findMedia()/getMediaPaths() take the same lock to read it.
            std::map<std::string, OTIO_NS::MediaReference*> mediaByPath;
            //! The same references keyed by an absolute, normalized path, so
            //! that a caller which opened the timeline with a relative path
            //! still finds them. mediaByPath keeps the paths as written,
            //! which is what getMediaPaths() reports.
            std::map<std::string, OTIO_NS::MediaReference*> mediaByNormalPath;
            OTIO_NS::TimeRange timeRange = time::invalidTimeRange;
            io::Info ioInfo;
            // The clip whose media references provide the video information,
            // and the information for each of those references. Both are
            // filled in while the timeline is read and only read afterwards,
            // so that getIOInfo() can follow the media reference key without
            // any I/O, and without touching the read cache from the main
            // thread.
            const OTIO_NS::Clip* videoInfoClip = nullptr;

            std::map<const OTIO_NS::MediaReference*, io::Info>
            videoInfoByReference;

            // The pixels per unit for OTIO spatial coordinates, taken from the
            // first clip that has them. The coordinates are unit-less, so a
            // reference is needed to map them onto a pixel size. Stays 1.0
            // when no clip has bounds, where it is unused.
            double boundsScale = 1.0;
            // The canvas shared by the whole timeline, the union of every
            // clip's spatial coordinates. Empty when no clip has bounds, which
            // leaves the layout to the image sizes as before. The offset
            // translates the canvas minimum to the origin.
            math::Size2i canvasSize;
            math::Vector2f canvasOffset;
            // The reference size used by Spatial::Normalize for clips that have
            // no spatial coordinates of their own, taken from the first video
            // clip.
            math::Size2i normalizeSize;

            // The largest resolution among the media references of the first
            // video clip. The canvas is built from this rather than from the
            // resolution of whichever reference happens to be active when the
            // timeline is read, so that switching to a higher resolution
            // reference is not capped by a canvas built for a proxy. Equal to
            // the resolution of the active reference when a clip has only one.
            math::Size2i maxVideoSize;
            uint64_t requestId = 0;

            struct VideoLayerData
            {
                VideoLayerData() {};
                VideoLayerData(VideoLayerData&&) = default;

                std::future<io::VideoData> image;
                std::future<io::VideoData> imageB;
                // The readers the futures came from, for cancelling what they
                // have queued; none for a sequence, which the pool decodes.
                std::shared_ptr<io::IVideoRead> read;
                std::shared_ptr<io::IVideoRead> readB;
                // The readers' own times of the frames, for telling them where
                // the playhead is in those times.
                OTIO_NS::RationalTime mediaTime;
                OTIO_NS::RationalTime mediaTimeB;
                std::string path;
                std::string pathB;
                std::optional<math::Box2f> bounds;
                std::optional<math::Box2f> boundsB;
                Transition transition = Transition::kNone;
                float transitionValue = 0.F;
            };
            struct PendingVideoRequest
            {
                PendingVideoRequest() {};
                PendingVideoRequest(PendingVideoRequest&&) = default;

                uint64_t id = 0;
                OTIO_NS::RationalTime time = time::invalidTime;
                io::Options options;
                std::promise<VideoFrame> promise;

                // Cancelled while in progress: finished like any other, with
                // whatever the reads return, since nobody is waiting.
                bool cancelled = false;

                std::vector<VideoLayerData> layerData;
            };

            struct AudioLayerData
            {
                AudioLayerData() {};
                AudioLayerData(AudioLayerData&&) = default;

                double seconds = -1.0;
                OTIO_NS::TimeRange timeRange;
                OTIO_NS::TimeRange clipTimeRange;
                std::future<io::AudioData> audio;
                std::optional<TransitionOffsets> inTransition;
                std::optional<TransitionOffsets> outTransition;
            };
            struct PendingAudioRequest
            {
                PendingAudioRequest() {};
                PendingAudioRequest(PendingAudioRequest&&) = default;

                uint64_t id = 0;
                double seconds = -1.0;
                io::Options options;
                std::promise<AudioFrame> promise;

                std::vector<AudioLayerData> layerData;

                // Set when the layers could not be worked out. The frame is
                // then returned with no layers at all (rather than as
                // silence) so that the caller does not cache it.
                bool failed = false;
            };

            // Shared between the main thread and the request thread; every field
            // is guarded by mutex. The request queues are filled by the main
            // thread (getVideo/getAudio, cancelRequests) and drained by the
            // request thread (_requests). stopped is set by the request thread at
            // shutdown and read by the main thread to reject late requests.
            // Where requests are served from; see setRequestPriority().
            struct RequestPriority
            {
                OTIO_NS::RationalTime time;
                bool reverse = false;
                bool playing = false;

                bool operator == (const RequestPriority&) const = default;
            };

            // Held for the whole of setTimeline(), which stops the request
            // thread and read pool, swaps in the new timeline, rebuilds the
            // state derived from it, and starts them back up. That sequence
            // assumes it is the only one running; getVideo(), getAudio() and
            // the rest of the state guarded by mutex below are unaffected
            // and do not need this lock.
            std::mutex setTimelineMutex;
            // Shared between the main thread and the request thread; every
            // field is guarded by mutex. The request queues are filled by the
            // main thread (getVideo/getAudio, cancelRequests) and drained by
            // the request thread (_requests). stopped is set by the request
            // thread at shutdown -- including the temporary shutdown inside
            // setTimeline() -- and read by the main thread to reject late
            // requests.
            struct Mutex
            {
                //! Where the pending video requests are served from.
                std::optional<RequestPriority> requestPriority;
                std::list<std::shared_ptr<PendingVideoRequest> > videoRequests;
                std::list<std::shared_ptr<PendingAudioRequest> > audioRequests;
                // Cancelled ids for the request thread to match against what
                // is in progress; see cancelRequests().
                std::vector<uint64_t> cancelledIds;

                OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline;
                bool otioTimelineChanged = false;
                // Written under this mutex by pollSeqWatches(), called from
                // the request thread's _tick(); drained and turned into a
                // framesFound->setAlways() by tick(), called on the main
                // thread the same way otioTimelineChanged already is.
                std::vector<OTIO_NS::TimeRange> foundFrames;
                bool stopped = false;
                std::string readError;
                size_t readErrorCount = 0;
                // The requested media reference keys, handed to the request
                // thread. The timeline wide key applies to clips that have no
                // entry of their own in clipMediaReferenceKeys. An empty key
                // leaves a clip on the media reference that OTIO has active.
                // The OTIO timeline itself is never written, so that it can be
                // read without locking; see Timeline::setMediaReferenceKey().
                std::string mediaReferenceKey;
                std::map<const OTIO_NS::Clip*, std::string> clipMediaReferenceKeys;
                bool mediaReferenceKeysChanged = false;
                std::mutex mutex;
            };
            Mutex mutex;
            // Owned by the request thread; no locking. The in-progress lists
            // hold requests whose IO futures are outstanding. thread and
            // running are the exceptions: the main thread starts the thread
            // (in _init, and again in setTimeline() once it has a new
            // timeline to hand it) and clears running (in ~Timeline, and in
            // setTimeline() before that) to ask it to stop; running is
            // atomic for that handoff.
            struct Thread
            {
                OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline;
                std::list<std::shared_ptr<PendingVideoRequest> >
                    videoRequestsInProgress;
                //! The priority last passed on to the readers.
                std::optional<RequestPriority> readersPriority;
                std::list<std::shared_ptr<PendingAudioRequest> >
                    audioRequestsInProgress;
                std::condition_variable cv;
                std::thread thread;
                std::atomic<bool> running { false };
                std::chrono::steady_clock::time_point logTimer;
                // Copies of the media reference keys, refreshed under the mutex
                // when the main thread changes them.
                std::string mediaReferenceKey;
                std::map<const OTIO_NS::Clip*, std::string> clipMediaReferenceKeys;
            };
            Thread thread;

            // Where sequence frames are decoded. One pool serves every clip in
            // the timeline rather than a reader thread per clip: with 198 clips
            // and room for ten readers, a single pass used to create and join a
            // thread nearly two hundred times.
            struct ReadPool
            {
                struct Task
                {
                    std::function<io::VideoData()> f;
                    std::promise<io::VideoData> promise;
                    //! The timeline time of the frame, for the priority.
                    std::optional<OTIO_NS::RationalTime> time;
                };
                std::vector<std::thread> threads;
                std::list<Task> tasks;
                std::condition_variable cv;
                std::mutex mutex;
                bool stopped = false;
                //! A copy of the request priority, guarded by the pool's mutex.
                std::optional<RequestPriority> priority;
            };
            ReadPool readPool;

            // Start and stop the decoding threads.
            void startReadPool(size_t threadCount);
            void stopReadPool();
            // Decode on the pool. The future carries an empty VideoData if the
            // decode throws, which is what a reader did with a failed frame.
            std::future<io::VideoData>
            submitRead(
                std::function<io::VideoData()>,
                const std::optional<OTIO_NS::RationalTime>& time = std::nullopt);

            // Give up on a request that has not resolved, so that a caller
            // waiting on its future is not left waiting forever. The frame
            // comes back empty and the reason goes to the log.
            void abandon(const std::shared_ptr<PendingVideoRequest>&);
            void abandon(const std::shared_ptr<PendingAudioRequest>&);

            // Global decoded-frame caches for stateful video readers
            // (currently just FFmpeg).  Kept separate from videoReadCache on
            // purpose: a VideoRead can be evicted and recreated by
            // videoReadCache under memory/clip-count pressure,
            // but the backward-scrub frames it accumulated should survive
            // that -- this map is what makes that possible. Effectively
            // unbounded (paths, not bytes), since the actual byte budget is
            // enforced per-entry by io::Cache::setMax().
            std::shared_ptr< io::Cache > frameCache;

            // This is currently unused.
            memory::LRUCache<std::string, std::shared_ptr<io::Cache> >
            pathFrameCache;
            std::shared_ptr<io::Cache> getFrameCache(const file::Path&);

            // Build a finished frame from a request whose futures are ready.
            // Calling these blocks on the layer futures via get(), so callers
            // must ensure readiness (poll with wait_for, or accept the block at
            // shutdown).
            VideoFrame videoFrame(PendingVideoRequest&);
            AudioFrame audioFrame(PendingAudioRequest&);
            // Resolve which media reference a clip should be read from, using
            // the thread-owned key state. Request thread only; the main thread
            // goes through Timeline::getMediaReference(), which takes the
            // mutex.
            OTIO_NS::MediaReference* mediaReference(const OTIO_NS::Clip*) const;

            //! Get a track child's trimmed range in its parent, from
            //! trimmedRangeInParent. Anything not covered by the cache, such
            //! as an item nested below a track, falls back to asking OTIO.
            std::optional<OTIO_NS::TimeRange> getTrimmedRangeInParent(
                const OTIO_NS::Composable*) const;

            //! Get the children of a track that can cover the given time,
            //! found by bisecting trackItems. A track that was not indexed
            //! gives back all of its children, so the caller still sees
            //! everything it used to.
            std::vector<OTIO_NS::Composable*> getTrackChildrenAt(
                const OTIO_NS::Track*,
                const OTIO_NS::RationalTime&) const;

            //! Sequences read as MissingFrames::Hold or MissingFrames::Black
            //! that had gaps when the timeline was last indexed, each tied to
            //! the clip whose own trimmed media window they were built from
            //! (not the whole asset -- a clip that only uses part of a longer
            //! render shouldn't be flagged for gaps outside the part it
            //! plays). Never populated for a bundle (.otioz), which is read
            //! as it was baked, or for Error/Skip/Gaps: Error
            //! throws rather than standing a frame in, and Skip/Gaps already
            //! decided the clip structure around what was there at open, so
            //! there's no "missing" left for a read to quietly paper over.
            struct SeqWatchEntry
            {
                const OTIO_NS::Clip* clip = nullptr;
                io::SeqWatch watch;
            };
            std::vector<SeqWatchEntry> seqWatches;
            size_t seqWatchCursor = 0;
            std::chrono::steady_clock::time_point seqWatchTimer;

            //! Floor on how often any one watch is rechecked -- round robin
            //! means a list of N watches is walked no faster than N times this.
            std::chrono::milliseconds seqWatchInterval{1000};

            //! Rebuild seqWatches from the current otioTimeline. Called right
            //! after indexTimeline(), everywhere indexTimeline() is called; a
            //! no-op for a bundle or for any policy but Hold/Black. Costs one
            //! findSeq() per sequence clip, the same per-clip cost
            //! indexTimeline()'s Skip/Gaps sibling (getRuns(), in the
            //! anonymous namespace above) already pays.
            void findSeqWatches();

            //! Poll one watch -- one per call, so a long watch list never
            //! costs more than a single findSeq() on any one _tick(). Returns
            //! the composed time ranges that gained frames, coalescing
            //! consecutive found frames into a range apiece rather than
            //! reporting one per frame.
            std::vector<OTIO_NS::TimeRange> pollSeqWatches();

            //! The observable side of the above; see
            //! Timeline::observeFramesFound().
            std::shared_ptr<observer::List<OTIO_NS::TimeRange> > framesFound;
        };
    } // namespace timeline
} // namespace tl
