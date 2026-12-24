// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include "mrvWidgets/mrViewer.h"

#include "mrvEdit/mrvEditAlgorithm.h"
#include "mrvEdit/mrvEditCallbacks.h"
#include "mrvEdit/mrvEditUtil.h"

#include "mrvUI/mrvDesktop.h"
#include "mrvUI/mrvUtil.h"

#include "mrvFl/mrvIO.h"

#include "mrvPanels/mrvPanelsCallbacks.h"

#ifdef MRV2_NETWORK
#include "mrvNetwork/mrvTCP.h"
#endif
#include "mrvNetwork/mrvMessage.h"

#include "mrvWidgets/mrvProgressReport.h"

#include "mrvIcons/Undo.h"
#include "mrvIcons/Undo_deactive.h"
#include "mrvIcons/Redo.h"
#include "mrvIcons/Redo_deactive.h"

#include "mrvCore/mrvHome.h"
#include "mrvCore/mrvFile.h"

#include "mrvOS/mrvI8N.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>

namespace fs = std::filesystem;

#include <FL/fl_utf8.h>

#include <tlTimeline/Util.h>

#include <tlDraw/Annotation.h>

#include <tlIO/System.h>

#include <tlCore/Path.h>
#include <tlCore/File.h>
#include <tlCore/FileInfo.h>
#include <tlCore/StringFormat.h>

#include <opentimelineio/clip.h>
#include <opentimelineio/editAlgorithm.h>
#include <opentimelineio/externalReference.h>
#include <opentimelineio/gap.h>
#include <opentimelineio/imageSequenceReference.h>
#include <opentimelineio/timeline.h>
#include <opentimelineio/transition.h>

namespace
{
    const char* kModule = "edit";
}

namespace mrv
{
    using OTIO_NS::RationalTime;
    using OTIO_NS::TimeRange;

    using OTIO_NS::Clip;
    using OTIO_NS::Composition;
    using OTIO_NS::Gap;
    using OTIO_NS::Item;
    using OTIO_NS::Timeline;
    using OTIO_NS::Track;
    using OTIO_NS::Transition;

    namespace
    {
        using OtioChildren = std::vector<
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Composable> >;

        using AnnotationList = std::vector<std::shared_ptr<draw::Annotation> >;

        struct FrameInfo
        {
            int trackIndex = 0;
            double rate = 0.0;
            std::string kind;
            OTIO_NS::SerializableObject::Retainer<Item> item;
        };

        //! Frames copied.  We store in a vector to copy from multiple tracks,
        //! (Audio and Video for example).
        std::vector<FrameInfo> copiedFrames;

        //! Undo/Redo queue element
        struct UndoRedo
        {
            std::string json;
            std::string fileName;
            AnnotationList annotations;
        };

        std::vector<UndoRedo> undoBuffer;
        std::vector<UndoRedo> redoBuffer;

        size_t otioIndex = 1;
        file::Path savedPath, savedAudioPath;

        //! Common start of the edit menu callbacks.  Shows or clears the
        //! status bar message on focus events.
        //!
        //! \return true if the callback was a focus event and the caller
        //!         should return immediately.
        bool handleFocusEvent(ViewerUI* ui, const char* message)
        {
            switch (Fl::callback_reason())
            {
            case FL_REASON_GOT_FOCUS:
                ui->uiStatusBar->message(message);
                return true;
            case FL_REASON_LOST_FOCUS:
                ui->uiStatusBar->message("");
                return true;
            default:
                return false;
            }
        }

        //
        // Timeline navigation helpers.
        //

        //! Snap a time to a whole number of frames at frameRate, returned in
        //! the time's own rate (samples for audio), rounded once at that rate.
        RationalTime snapToFrame(
            const RationalTime& t, const double frameRate,
            const bool floorIt = false)
        {
            const double frames = t.rescaled_to(frameRate).value();
            const RationalTime whole(
                floorIt ? std::floor(frames + 1e-6) : std::round(frames),
                frameRate);
            return RationalTime(std::round(whole.rescaled_to(t.rate()).value()), t.rate());
        }

        //! Return only the tracks of a stack (skipping nested stacks).
        std::vector<Track*> getTrackList(OTIO_NS::Stack* stack)
        {
            std::vector<Track*> out;
            for (const auto& child : stack->children())
            {
                if (auto track = dynamic_cast<Track*>(child.value))
                    out.push_back(track);
            }
            return out;
        }

        //! Return the compositions (tracks) of a timeline.
        std::vector<Composition*> getTracks(OTIO_NS::Timeline* timeline)
        {
            std::vector<Composition*> out;
            if (!timeline)
                return out;
            for (const auto& child : timeline->tracks()->children())
            {
                if (auto composition = dynamic_cast<Composition*>(child.value))
                    out.push_back(composition);
            }
            return out;
        }

        std::vector<Composition*> getTracks(TimelinePlayer* player)
        {
            return getTracks(player->getTimeline());
        }

        //! Return the tracks of a certain kind (video or audio).
        std::vector<Track*> filterTracks(
            const std::vector<Composition*>& compositions,
            const std::string& kind)
        {
            std::vector<Track*> out;
            for (auto composition : compositions)
            {
                auto track = dynamic_cast<Track*>(composition);
                if (track && track->kind() == kind)
                    out.push_back(track);
            }
            return out;
        }

        bool hasTrackOfKind(
            const std::vector<Composition*>& compositions,
            const std::string& kind)
        {
            return !filterTracks(compositions, kind).empty();
        }

        Track* trackAt(const OtioChildren& tracks, int index)
        {
            if (index < 0 || static_cast<size_t>(index) >= tracks.size())
                return nullptr;
            return dynamic_cast<Track*>(tracks[index].value);
        }

        OTIO_NS::Composable* childAt(const Track* track, int index)
        {
            if (!track || index < 0 ||
                static_cast<size_t>(index) >= track->children().size())
                return nullptr;
            return track->children()[index].value;
        }

        //! Find the first video item (or clip) at a given time.
        Item* findFirstVideoItem(
            const std::vector<Composition*>& compositions,
            const RationalTime& time, bool onlyClips)
        {
            OTIO_NS::ErrorStatus errorStatus;
            for (auto track :
                 filterTracks(compositions, Track::Kind::video))
            {
                auto child = track->child_at_time(time, &errorStatus).value;
                Item* item = onlyClips
                                 ? static_cast<Item*>(dynamic_cast<Clip*>(child))
                                 : dynamic_cast<Item*>(child);
                if (item)
                    return item;
            }
            return nullptr;
        }

        //! Call fn(track, clip) for each clip of the timeline's tracks.
        //! If onlyVideoAndAudio is set, other kinds of tracks are skipped.
        template <typename Fn>
        void forEachClip(OTIO_NS::Stack* stack, bool onlyVideoAndAudio, Fn fn)
        {
            for (auto track : getTrackList(stack))
            {
                if (onlyVideoAndAudio &&
                    track->kind() != Track::Kind::video &&
                    track->kind() != Track::Kind::audio)
                    continue;

                for (const auto& child : track->children())
                {
                    if (auto clip = dynamic_cast<Clip*>(child.value))
                        fn(track, clip);
                }
            }
        }

        //! Call fn(media) for all the media references of a clip.
        template <typename Fn>
        void forEachMedia(Clip* clip, Fn fn)
        {
            const auto medias = clip->media_references();
            if (!medias.empty())
            {
                for (const auto& entry : medias)
                    fn(entry.second);
            }
            else
            {
                fn(clip->media_reference());
            }
        }

        //! Convert a move's from track / from index to a composable.
        OTIO_NS::Composable* toComposable(
            OTIO_NS::Timeline* timeline, const timeline::MoveData& move)
        {
            auto track =
                trackAt(timeline->tracks()->children(), move.fromTrack);
            return childAt(track, move.fromIndex);
        }

        //! Return the item for each move (nullptr if it is not an item).
        std::vector<OTIO_NS::Item*> getSelectedItems(
            OTIO_NS::Timeline* timeline,
            const std::vector<timeline::MoveData>& moves)
        {
            std::vector<OTIO_NS::Item*> out;
            for (const auto& move : moves)
                out.push_back(
                    dynamic_cast<Item*>(toComposable(timeline, move)));
            return out;
        }

        //! Return the transition for each move (nullptr if it is not a
        //! transition).
        std::vector<OTIO_NS::Transition*> getSelectedTransitions(
            OTIO_NS::Timeline* timeline,
            const std::vector<timeline::MoveData>& moves)
        {
            std::vector<OTIO_NS::Transition*> out;
            for (const auto& move : moves)
                out.push_back(
                    dynamic_cast<Transition*>(toComposable(timeline, move)));
            return out;
        }

        OTIO_NS::RationalTime getTime(TimelinePlayer* player)
        {
            const OTIO_NS::TimeRange timeline_range = player->timeRange();
            const OTIO_NS::RationalTime startTime = timeline_range.start_time();
            return player->currentTime() - startTime;
        }

        //! Add a child at the end of a composition, logging any error.
        void appendChild(Composition* parent, OTIO_NS::Composable* child)
        {
            OTIO_NS::ErrorStatus errorStatus;
            parent->append_child(child, &errorStatus);
            if (OTIO_NS::is_error(errorStatus))
            {
                LOG_DEBUG("append_child(" << child->name() << ") failed with:");
                LOG_ERROR(errorStatus.full_description);
            }
        }

        //! Insert a child at an index, or append it if the index is not
        //! valid.
        void insertOrAppendChild(
            Composition* parent, int index, OTIO_NS::Composable* child)
        {
            if (index < 0 ||
                static_cast<size_t>(index) >= parent->children().size())
            {
                appendChild(parent, child);
                return;
            }

            OTIO_NS::ErrorStatus errorStatus;
            parent->insert_child(index, child, &errorStatus);
            if (OTIO_NS::is_error(errorStatus))
            {
                LOG_DEBUG(
                    "insert_child(" << child->name() << ") " << index
                                    << " failed with:");
                LOG_ERROR(errorStatus.full_description);
            }
        }

        //! Add an audio track to the timeline if it has none.
        //!
        //! \return true if a track was added.
        bool ensureAudioTrack(
            OTIO_NS::Timeline* timeline,
            std::vector<Composition*>& compositions);

        //
        // Timeline (de)serialization helpers.
        //

        OTIO_NS::Timeline* createTimelineFromString(const std::string& s)
        {
            OTIO_NS::ErrorStatus error;
            auto timeline = dynamic_cast<OTIO_NS::Timeline*>(
                OTIO_NS::Timeline::from_json_string(s, &error));
            if (!timeline)
            {
                LOG_DEBUG("Could not create timeline object:");
                LOG_ERROR(error.full_description);
                LOG_ERROR(".json string that failed:");
                LOG_ERROR(s);
                return nullptr;
            }
            return timeline;
        }

        //! Duplicate a timeline.  Returns nullptr on failure.
        OTIO_NS::Timeline* duplicateTimeline(const OTIO_NS::Timeline* timeline)
        {
            const auto startTimeOpt = timeline->global_start_time();
            auto out = createTimelineFromString(timeline->to_json_string());
            if (!out)
                return nullptr;
            out->set_global_start_time(startTimeOpt);
            return out;
        }

        //! Return a private copy of the player's OTIO timeline.
        //!
        //! Never modify what player->getTimeline() returns: the timeline's
        //! request thread reads it without a lock. Modify a copy and pass it
        //! to setTimeline() or updateTimeline(), which stop that thread
        //! before swapping it in.
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>
        editableTimeline(TimelinePlayer* player)
        {
            const auto& live = player->getTimeline();
            if (!live)
                return nullptr;
            return duplicateTimeline(live);
        }

        AnnotationList deepCopyAnnotations(const AnnotationList& originalAnnotations)
        {
            std::vector<draw::Annotation> flatAnnotations;
            for (const auto& annotation : originalAnnotations)
                flatAnnotations.push_back(*annotation);

            Message json = flatAnnotations;

            AnnotationList annotations;
            for (const auto& j : json)
                annotations.push_back(draw::messageToAnnotation(j));
            return annotations;
        }

        void updateTimeline(OTIO_NS::Timeline* timeline, ViewerUI* ui,
                            bool keepPosition = false)
        {
            auto player = ui->uiView->getTimelinePlayer();
            if (!player || !timeline)
                return;

            auto time = player->currentTime();

            // The global start time (an .otio timecode start time) is reset
            // below, so the timeline will start at 0.
            auto annotations = deepCopyAnnotations(player->getAllAnnotations());

#if !defined(__EMSCRIPTEN__) && defined(TLRENDER_FFMPEG)
            auto voannotations = player->getAllVoiceAnnotations();
#endif


            // Update the view player's timeline.  Nothing is written to
            // timeline here, as it may be the live one.
            player->setTimeline(timeline);
            const double rate = time.rate();
            player->setSpeed(rate);
            const auto startTime = OTIO_NS::RationalTime(0, rate);
            const OTIO_NS::TimeRange timeRange(
                startTime,
                timeline->duration().rescaled_to(rate));
            player->resetInPoint();
            player->resetOutPoint();
            player->setAllAnnotations(annotations);
#if !defined(__EMSCRIPTEN__) && defined(TLRENDER_FFMPEG)
            player->setAllAnnotations(voannotations);
#endif
            //
            // Handle timeline
            //
            const bool framed = ui->uiTimeline->hasFrameView();
            const bool autoScroll = ui->uiTimeline->hasScrollToCurrentFrame();
            const double zoom = ui->uiTimeline->getViewZoom();
            const math::Vector2i pos = ui->uiTimeline->getViewPos();

            ui->uiTimeline->setScrollToCurrentFrame(false);


            auto model = App::app->filesModel();
            auto item = model->observeA()->get();

            if (!keepPosition || !file::isTemporaryEDL(item->path))
            {
                ui->uiTimeline->setTimelinePlayer(nullptr);
                ui->uiTimeline->setTimelinePlayer(player);
                ui->uiTimeline->frameView();
            }

            ui->uiTimeline->redraw();

            // Set the start and end frame
            const auto one_frame = RationalTime(1.0, rate);
            auto endTime = startTime + timeline->duration() - one_frame;
            endTime = endTime.rescaled_to(rate);
#ifdef __EMSCRIPTEN__
            auto c = ui;
#else
            TimelineClass* c = ui->uiTimeWindow;
#endif
            c->uiStartFrame->setTime(startTime);
            c->uiEndFrame->setTime(endTime);
            player->seek(time);

            ui->uiTimeline->setScrollToCurrentFrame(autoScroll);
        }

        //! Return whether a timeline has all empty tracks.
        bool hasEmptyTracks(OTIO_NS::Stack* stack)
        {
            for (auto track : getTrackList(stack))
            {
                if (!track->children().empty())
                    return false;
            }
            return true;
        }

        // Routine to verify a clip is available.
        bool verifySourceItem(int index)
        {
            auto model = App::app->filesModel();
            const auto& sourceItems = model->observeFiles()->get();
            if (index < 0 || index >= sourceItems.size())
            {
                LOG_ERROR(_("Invalid index for add clip to timeline."));
                return false;
            }
            return true;
        }

        //! Auxiliary function to copy a frame from a track and item.
        void copy_frame_from_track(
            Composition* composition, Item* item, const RationalTime& time)
        {
            auto track = dynamic_cast<Track*>(composition);
            if (!track)
            {
                LOG_ERROR(composition->name() << " is not a track.");
                return;
            }

            OTIO_NS::ErrorStatus errorStatus;
            const auto clip_range = item->trimmed_range(&errorStatus);
            if (is_error(errorStatus))
            {
                LOG_DEBUG(item->name() << " has no trimmed_range.");
                return;
            }
            const auto track_range = item->trimmed_range_in_parent(&errorStatus);
            if (is_error(errorStatus))
            {
                LOG_DEBUG(item->name() << " is not attached to a track.");
                return;
            }

            auto clonedItem = dynamic_cast<Item*>(item->clone());
            if (!clonedItem)
                return;

            const auto one_frame = RationalTime(1.0, time.rate());
            clonedItem->set_source_range(TimeRange(
                time - track_range.value().start_time() +
                    clip_range.start_time(),
                one_frame));

            FrameInfo frame;
            frame.trackIndex = composition->parent()->index_of_child(composition);
            frame.kind = track->kind();
            frame.rate = track->trimmed_range().duration().rate();
            frame.item = clonedItem;
            copiedFrames.push_back(frame);
        }

        //! Highest video and sample rates of the copied frames.
        void getCopiedFrameRates(double& videoRate, double& sampleRate)
        {
            for (const auto& frame : copiedFrames)
            {
                if (frame.kind == Track::Kind::video)
                    videoRate = std::max(videoRate, frame.rate);
                else if (frame.kind == Track::Kind::audio)
                    sampleRate = std::max(sampleRate, frame.rate);
            }
        }

        //
        // Media path helpers.
        //

        std::string currentDirectory()
        {
            char currentDir[4096];
            if (fl_getcwd(currentDir, sizeof(currentDir)) == nullptr)
            {
                LOG_ERROR(_("Could not get current path."));
                return std::string();
            }
            return currentDir;
        }

        //! Return the absolute directory of a path.
        std::string absoluteDirectory(const file::Path& path)
        {
            if (path.isAbsolute())
                return path.getDirectory();

            std::string out = currentDirectory();
            out += '/' + path.getDirectory();
            return out;
        }

        void makeMediaToTemp(
            OTIO_NS::MediaReference* media, const std::string& directory,
            const file::PathOptions& options)
        {
            if (auto ref = dynamic_cast<OTIO_NS::ExternalReference*>(media))
            {
                auto path = timeline::getPath(media, directory, options);
                const bool listdir = false;
                ref->set_target_url(directory + path.getFileName(listdir));
            }
            else if (
                auto ref =
                    dynamic_cast<OTIO_NS::ImageSequenceReference*>(media))
            {
                ref->set_target_url_base(directory);
            }
        }

        void makeMediaAbsolute(
            OTIO_NS::MediaReference* media, const std::string& directory,
            const file::PathOptions& options)
        {
            if (auto ref = dynamic_cast<OTIO_NS::ExternalReference*>(media))
            {
                file::Path urlPath(ref->target_url());
                if (!urlPath.isAbsolute())
                {
                    urlPath = timeline::getPath(media, directory, options);
                    ref->set_target_url(urlPath.get());
                }
            }
            else if (
                auto ref =
                    dynamic_cast<OTIO_NS::ImageSequenceReference*>(media))
            {
                file::Path urlPath(ref->target_url_base());
                if (!urlPath.isAbsolute())
                {
                    urlPath = timeline::getPath(media, directory, options);
                    ref->set_target_url_base(urlPath.getDirectory());
                }
            }
        }

        //! This routine makes paths absolute if possible.
        //! It uses the information from the current media item.
        void makePathsAbsolute(OTIO_NS::Timeline* timeline, ViewerUI* ui)
        {
            auto model = App::app->filesModel();
            auto item = model->observeA()->get();
            if (!item)
                return;

            auto stack = timeline->tracks();
            auto path = item->path;
            auto audioPath = item->audioPath.isEmpty() ? path : item->audioPath;

            if (file::isTemporaryEDL(path))
            {
                // A timeline with a single video (or audio) clip uses the
                // path we saved the last time.
                int videoClips = 0;
                int audioClips = 0;
                forEachClip(
                    stack, true,
                    [&](Track* track, Clip*)
                    {
                        if (track->kind() == Track::Kind::video)
                            ++videoClips;
                        else
                            ++audioClips;
                    });
                if (videoClips == 1)
                    path = savedPath;
                if (audioClips == 1)
                    audioPath = savedAudioPath;
            }

            const std::string directory = absoluteDirectory(path);
            const std::string audioDirectory = absoluteDirectory(audioPath);

            file::PathOptions options;
            forEachClip(
                stack, true,
                [&](Track* track, Clip* clip)
                {
                    const std::string& dir =
                        track->kind() == Track::Kind::video ? directory
                                                            : audioDirectory;
                    forEachMedia(
                        clip,
                        [&](OTIO_NS::MediaReference* media)
                        { makeMediaAbsolute(media, dir, options); });
                });

            savedPath = path;
            savedAudioPath = audioPath;
        }

        //! This routine tries to change all paths of a timeline, to make them
        //! relative to the otioFile location.
        void makePathsRelative(OTIO_NS::Stack* stack, const std::string& otioFile)
        {
            fs::path otioFilePath(otioFile);
            forEachClip(
                stack, false,
                [&](Track*, Clip* clip)
                {
                    auto media = clip->media_reference();
                    if (auto ref =
                            dynamic_cast<OTIO_NS::ExternalReference*>(media))
                    {
                        file::Path urlPath(ref->target_url());
                        urlPath = getRelativePath(urlPath, otioFilePath);
                        ref->set_target_url(urlPath.get());
                    }
                    else if (
                        auto ref =
                            dynamic_cast<OTIO_NS::ImageSequenceReference*>(
                                media))
                    {
                        file::Path urlPath(
                            ref->target_url_base() + "/" + ref->name_prefix());
                        urlPath = getRelativePath(urlPath, otioFilePath);
                        ref->set_target_url_base(urlPath.getDirectory());
                    }
                });
        }


        bool isOTIOZ()
        {
            auto model = App::app->filesModel();
            auto item = model->observeA()->get();
            if (!item)
                return false;
            return file::isOTIOZ(item->path);
        }

        //! This routine makes paths absolute to /tmp directory if possible.
        //! It uses the information from the current media item.
        void makePathsToTemp(OTIO_NS::Timeline* timeline, ViewerUI* ui)
        {
#ifndef __EMSCRIPTEN__
            auto model = App::app->filesModel();
            auto item = model->observeA()->get();
            if (!item || !file::isOTIOZ(item->path))
                return;

            const std::string directory = mrv::tmppath() + "/media/";

            file::PathOptions options;
            forEachClip(
                timeline->tracks(), true,
                [&](Track*, Clip* clip)
                {
                    forEachMedia(
                        clip,
                        [&](OTIO_NS::MediaReference* media)
                        { makeMediaToTemp(media, directory, options); });
                });
#endif
        }

        std::string _otioFilename(ViewerUI* ui)
        {
#ifdef _WIN32
            const char* prefix = "EDL0x";
#else
            const char* prefix = "EDL";
#endif
            char buf[256];
            snprintf(buf, sizeof(buf), "%s%p.%zu.otio", prefix, ui, otioIndex);
            return tmppath() + '/' + buf;
        }

        void toOtioFile(OTIO_NS::Timeline* timeline, ViewerUI* ui)
        {
            auto model = App::app->filesModel();
            if (model->observeAIndex()->get() < 0)
                return;

            auto item = model->observeA()->get();
            if (!item || timeline->tracks()->children().empty())
                return;

            std::string otioFile;
            bool reloadMedia = false;
            if (file::isTemporaryEDL(item->path))
            {
                otioFile = item->path.get();
            }
            else
            {
                otioFile = otioFilename(ui);

                // Needed to reload the movie and change it from .otioz to
                // EDL0x****.otio
                reloadMedia = true;
            }

            timeline->to_json_file(otioFile);
            item->path = file::Path(otioFile);

            if (reloadMedia)
            {
                // Reset the item's timeline::Timeline
                item->timeline.reset();
                refresh_media_cb(nullptr, ui);
            }

            // Needed to refresh the file caches.
            refresh_file_cache_cb(nullptr, ui);
        }

        //! Round all the items of a track to a rate.
        void roundItemsToRate(Track* track, double rate)
        {
            if (rate <= 0.0)
                return;
            for (const auto& child : track->children())
            {
                auto item = dynamic_cast<Item*>(child.value);
                if (!item)
                    continue;
                const auto range = item->trimmed_range();
                item->set_source_range(TimeRange(
                    range.start_time().rescaled_to(rate).round(),
                    range.duration().rescaled_to(rate).round()));
            }
        }

        //! Change clips' source range to use the highest video and audio
        //! sample rate.  Also returns the largest time range for the timeline.
        //!
        //! videoRate and sampleRate are in/out parameters: they are only
        //! raised, never lowered.
        void sanitizeVideoAndAudioRates(
            OTIO_NS::Timeline* timeline, TimeRange& timeRange, double& videoRate,
            double& sampleRate)
        {
            timeRange = time::invalidTimeRange;
            const auto tracks = getTrackList(timeline->tracks());

            // Find the highest video and audio rates.
            for (auto track : tracks)
            {
                double* rate = nullptr;
                if (track->kind() == Track::Kind::video)
                    rate = &videoRate;
                else if (track->kind() == Track::Kind::audio)
                    rate = &sampleRate;
                if (!rate)
                    continue;

                for (const auto& child : track->children())
                {
                    if (auto item = dynamic_cast<Item*>(child.value))
                        *rate = std::max(
                            *rate, item->trimmed_range().duration().rate());
                }
            }

            // Change all items to those rates.
            for (auto track : tracks)
            {
                if (track->kind() == Track::Kind::video)
                {
                    roundItemsToRate(track, videoRate);
                    const TimeRange range = track->trimmed_range();
                    if (range.duration() >= timeRange.duration())
                        timeRange = range;
                }
                else if (track->kind() == Track::Kind::audio)
                {
                    roundItemsToRate(track, sampleRate);
                }
            }
        }

        //
        // Annotation helpers.
        //

        //! Remove annotations that are not in the time range.
        AnnotationList removeAnnotations(
            const TimeRange& range, const AnnotationList& annotations)
        {
            AnnotationList out;
            // Add annotations that are for all frames.
            for (const auto& a : annotations)
            {
                if (a->allFrames)
                    out.push_back(a);
            }
            // Append annotations that intersect the range.
            for (const auto& a : annotations)
            {
                if (!a->allFrames && range.contains(a->time))
                    out.push_back(a);
            }
            return out;
        }

        //! Offset annotations after time by offset.  Used in cut/insert frame.
        //!
        //! A positive offset (insert) shifts all annotations at or after
        //! time.  A negative offset (cut) removes the annotations in
        //! [time, time - offset) and shifts all the ones after.
        //!
        //! The annotations passed in are shared with the undo/redo queues,
        //! so shifted ones are copied instead of modified in place.
        AnnotationList offsetAnnotations(
            const RationalTime& time, const RationalTime& offset,
            const AnnotationList& annotations)
        {
            const RationalTime firstShifted =
                offset.value() < 0.0 ? time - offset : time;

            AnnotationList out;
            for (const auto& a : annotations)
            {
                if (a->allFrames || a->time < time)
                {
                    out.push_back(a);
                }
                else if (a->time >= firstShifted)
                {
                    auto shifted = std::make_shared<draw::Annotation>(*a);
                    shifted->time += offset;
                    out.push_back(shifted);
                }
            }
            return out;
        }

        //! Routine used to add annotations to the end of the timeline,
        //! once a clip is added.
        AnnotationList addAnnotations(
            const RationalTime& duration, const AnnotationList& playerAnnotations,
            const TimeRange& clipRange, const AnnotationList& clipAnnotations)
        {
            // Shallow copy player annotations
            AnnotationList out = playerAnnotations;

            // Do a deep copy of all clip annotations.
            for (auto& a : deepCopyAnnotations(clipAnnotations))
            {
                if (!clipRange.contains(a->time))
                    continue;
                a->time += duration;
                out.push_back(a);
            }
            return out;
        }

        //
        // Undo / Redo helpers.
        //

        //! Switches to EDL clip for timeline processing during an Undo/Redo.
        bool switchToEDL(const std::string& fileName)
        {
            auto model = App::app->filesModel();
            auto Aitem = model->observeA()->get();
            if (!Aitem)
                return false;

            if (Aitem->path.get() == fileName)
                return true;

            // Not on undo/redo EDL item, look for it.
            const auto items = model->observeFiles()->get();
            const auto it = std::find_if(
                items.begin(), items.end(),
                [&](const auto& item) { return item->path.get() == fileName; });

            if (it == items.end())
            {
                /* xgettext:c++-format */
                std::string err =
                    string::Format(_("EDL item '{0}' no longer loaded.  "
                                     "Cannot undo or redo."))
                        .arg(fileName);
                LOG_ERROR(err);
                return false;
            }

            model->setA(static_cast<int>(it - items.begin()));
            return true;
        }

        //! Return the EDL name for the Undo/Redo queue.
        std::string getEDLName(ViewerUI* ui)
        {
            auto model = App::app->filesModel();
            auto Aitem = model->observeA()->get();
            if (!Aitem || !file::isTemporaryEDL(Aitem->path))
                return _otioFilename(ui);
            return Aitem->path.get();
        }

        //! Drop the undo entry that edit_store_undo() just pushed, when the
        //! operation turned out not to change anything.
        void discardUndo(size_t sizeBefore, ViewerUI* ui)
        {
            if (undoBuffer.size() <= sizeBefore)
                return;
            undoBuffer.pop_back();
            if (undoBuffer.empty())
            {
                ui->uiUndoEdit->bind_image(MRV2_LOAD_SVG(Undo_deactive));
                ui->uiUndoEdit->deactivate();
            }
        }

        //! \return true for the moves that trim an item's range.
        bool isTrimMove(const tl::timeline::MoveType type)
        {
            return type == tl::timeline::MoveType::Trim ||
                   type == tl::timeline::MoveType::RollLeft ||
                   type == tl::timeline::MoveType::RollRight;
        }

        //! Apply start (in_offset) and duration (out_offset) offsets to the
        //! item of a move, in the new, undo-safe timeline.
        //! \return the item, with its range before and after.
        Item* trimItem(
            const tl::timeline::MoveData& move, OTIO_NS::Timeline* timeline,
            TimeRange& origRange, TimeRange& newRange)
        {
            const auto tracks = timeline->tracks()->children();
            auto item = dynamic_cast<Item*>(
                childAt(trackAt(tracks, move.fromTrack), move.fromOtioIndex));
            if (!item)
            {
                LOG_ERROR("Invalid otio item index for trim");
                return nullptr;
            }

            const double videoRate = move.out_offset.rate();

            origRange = item->trimmed_range();
            auto start =
                snapToFrame(origRange.start_time() + move.in_offset, videoRate);
            auto duration =
                snapToFrame(origRange.duration() + move.out_offset, videoRate);
            newRange = TimeRange(start, duration);

            if (auto clip = dynamic_cast<Clip*>(item))
            {
                OTIO_NS::ErrorStatus status;
                const auto available = clip->available_range(&status);
                if (!OTIO_NS::is_error(status))
                {
                    newRange = newRange.clamped(available);
                }
                else
                {
                    if (start.value() < 0.F)
                        start = RationalTime(0.F, start.rate());
                    if (duration.value() < 1.F)
                        duration = RationalTime(1.F, duration.rate());
                    newRange = TimeRange(start, duration);
                }
                clip->set_source_range(newRange);
            }
            else if (auto gap = dynamic_cast<OTIO_NS::Gap*>(item))
            {
                if (start.value() < 0.F)
                    start = RationalTime(0.F, start.rate());
                if (duration.value() < 1.F)
                    duration = RationalTime(1.F, duration.rate());
                newRange = TimeRange(start, duration);
                gap->set_source_range(newRange);
            }
            return item;
        }

        //! Apply Trim, Slip and Roll moves.
        void applyTrimMoves(
            std::vector<tl::timeline::MoveData> moves, OTIO_NS::Timeline* timeline)
        {
            // Rolls insert gaps, which shifts the otio indexes of the
            // following items, so go from the last item to the first.
            std::sort(
                moves.begin(), moves.end(),
                [](const tl::timeline::MoveData& a, const tl::timeline::MoveData& b)
                {
                    if (a.fromTrack != b.fromTrack)
                        return a.fromTrack < b.fromTrack;
                    return a.fromOtioIndex > b.fromOtioIndex;
                });

            for (const auto& move : moves)
            {
                TimeRange origRange, newRange;
                auto item = trimItem(move, timeline, origRange, newRange);
                if (!item || move.type == tl::timeline::MoveType::Trim)
                    continue;
                if (!dynamic_cast<Clip*>(item))
                    continue;

                // Roll: fill what was trimmed away with a gap.
                auto track = dynamic_cast<Track*>(item->parent());
                if (!track)
                    continue;

                const auto gapDuration = origRange.duration() - newRange.duration();
                if (gapDuration.value() <= 0.F)
                    continue;

                const TimeRange gapRange(
                    RationalTime(0, gapDuration.rate()), gapDuration);
                if (move.type == tl::timeline::MoveType::RollLeft &&
                    newRange.start_time() > origRange.start_time())
                {
                    track->insert_child(move.fromOtioIndex, new OTIO_NS::Gap(gapRange));
                }
                else if (move.type == tl::timeline::MoveType::RollRight)
                {
                    track->insert_child(
                        move.fromOtioIndex + 1, new OTIO_NS::Gap(gapRange));
                }
            }
        }

    } // anonymous namespace

    std::string otioFilename(ViewerUI* ui)
    {
        auto out = _otioFilename(ui);
        ++otioIndex;
        return out;
    }

    file::Path getRelativePath(const file::Path& path, const fs::path& fileName)
    {
        fs::path filePath = path.get();
        // Make file absolute, then remove it, leaving directory
        fs::path directory = fs::absolute(fileName).parent_path();
        fs::path relative = fs::relative(filePath, directory);
        std::string file = tl::file::fromFileSystem(relative);
        if (file.empty())
            return path;
        return file::Path(file);
    }

    void makePathsAbsolute(TimelinePlayer* player, ViewerUI* ui)
    {
        // Bundled (.otioz) paths are handled by edit_store_undo().
        if (isOTIOZ())
            return;
        auto timeline = editableTimeline(player);
        if (!timeline)
            return;
        makePathsAbsolute(timeline, ui);
        // Only swap the copy in if a path actually changed.
        if (timeline->to_json_string() !=
            player->getTimeline()->to_json_string())
            player->setTimeline(timeline);
    }

    void edit_store_undo(TimelinePlayer* player, ViewerUI* ui)
    {
        player->stop();

        auto currentTimeline = player->getTimeline();
        if (!currentTimeline)
            return;

        UndoRedo buffer;
        buffer.annotations = player->getAllAnnotations();

        OTIO_NS::SerializableObject::Retainer<Timeline> timeline(
            duplicateTimeline(currentTimeline));
        if (!timeline)
            return;

        if (isOTIOZ())
        {
            auto model = App::app->filesModel();
            auto item = model->observeA()->get();
            if (!item)
                return;

            makePathsToTemp(timeline, ui);

            if (item->timeline)
            {
                auto progress = std::make_unique<ProgressReport>(
                    App::ui->uiMain, 0, 100, _("Unzipping"));
                progress->show();
                Fl::check();

                const std::string dir = mrv::tmppath() + "/media";
                item->timeline->expandOTIOZ(
                    dir,
                    [&](bool& aborted, const std::string&, size_t done,
                        size_t total)
                    {
                        progress->set_end(total);
                        progress->set_value(done);

                        if (!progress->window() || !progress->window()->shown())
                            aborted = true;

                        Fl::check();
                    });
            }
            item->timeline.reset();
        }
        else
        {
            makePathsAbsolute(timeline, ui);
        }

        const std::string state = timeline->to_json_string();

        // Don't store anything if no change.
        if (!undoBuffer.empty() && undoBuffer.back().json == state)
            return;

        // Update view's with the undoBuffer contents.
        // We update the timeline viewport at the end of the operations.
        player = ui->uiView->getTimelinePlayer();
        player->setTimeline(timeline.value);

        // Store timeline string and EDL name.
        buffer.json = state;
        buffer.fileName = getEDLName(ui);

        undoBuffer.push_back(buffer);
        ui->uiUndoEdit->activate();
        ui->uiUndoEdit->bind_image(MRV2_LOAD_SVG(Undo));
    }

    void edit_clear_redo(ViewerUI* ui)
    {
        redoBuffer.clear();
        ui->uiRedoEdit->deactivate();
        ui->uiRedoEdit->bind_image(MRV2_LOAD_SVG(Redo_deactive));

        App::unsaved_edits = true;
        ui->uiMain->update_title_bar();
    }

    bool edit_has_undo()
    {
        return !undoBuffer.empty();
    }

    bool edit_has_redo()
    {
        return !redoBuffer.empty();
    }

    void edit_store_redo(TimelinePlayer* player, ViewerUI* ui)
    {
        auto timeline = player->getTimeline();
        if (!timeline)
            return;

        const std::string state = timeline->to_json_string();

        // Don't store anything if no change.
        if (!redoBuffer.empty() && redoBuffer.back().json == state)
            return;

        toOtioFile(timeline, ui);

        UndoRedo buffer;
        buffer.json = state;
        buffer.fileName = getEDLName(ui);
        player = ui->uiView->getTimelinePlayer();
        buffer.annotations = player->getAllAnnotations();
        redoBuffer.push_back(buffer);
        ui->uiRedoEdit->activate();
        ui->uiRedoEdit->bind_image(MRV2_LOAD_SVG(Redo));
    }

    namespace
    {
        //! Copy the frame(s) at the current time to copiedFrames.
        void copyFramesAtCurrentTime(ViewerUI* ui)
        {
            auto player = ui->uiView->getTimelinePlayer();
            if (!player)
                return;

            auto timeline = editableTimeline(player);
            if (!timeline)
                return;

            if (isOTIOZ())
                makePathsToTemp(timeline, ui);
            else
                makePathsAbsolute(timeline, ui);

            const auto time = getTime(player);

            copiedFrames.clear();

            for (auto composition : getTracks(timeline))
            {
                OTIO_NS::ErrorStatus errorStatus;
                auto item = dynamic_cast<Item*>(
                    composition->child_at_time(time, &errorStatus).value);
                if (!item || OTIO_NS::is_error(errorStatus))
                    continue;
                copy_frame_from_track(composition, item, time);
            }

#ifdef MRV2_NETWORK
            tcp->pushMessage("Edit/Frame/Copy", time);
#endif
        }
    } // anonymous namespace

    void edit_frame_copy_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Copy a Frame.")))
            return;

        copyFramesAtCurrentTime(ui);
    }

    void edit_frame_cut_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Cut a Frame.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        auto time = getTime(player);

        copyFramesAtCurrentTime(ui);

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        const auto tracks = timeline->tracks()->children();

        const auto one_frame = RationalTime(1.0, time.rate());
        const auto half_frame = RationalTime(0.4, time.rate());
        const RationalTime out_time = time + one_frame;

        OTIO_NS::ErrorStatus errorStatus;
        for (const auto& frame : copiedFrames)
        {
            auto track = trackAt(tracks, frame.trackIndex);
            if (!track)
                continue;

            if (!dynamic_cast<Item*>(track->child_at_time(time, &errorStatus).value))
                continue;

            // Cut first at current time
            OTIO_NS::algo::slice(track, time);

            // Cut again at current time + 1 frame
            OTIO_NS::algo::slice(track, out_time);

            // Adjust time by almost half a frame to avoid rounding issues in
            // the audio tracks.
            const auto trackTime = time + half_frame;

            // Get the cut item
            auto item = dynamic_cast<Item*>(
                track->child_at_time(trackTime, &errorStatus).value);
            if (!item)
                continue;

            const int index = track->index_of_child(item);
            if (index < 0 ||
                static_cast<size_t>(index) >= track->children().size())
                continue;

            // Remove the cut item (ie. one frame).
            track->remove_child(index);
        }

        auto annotations =
            offsetAnnotations(time, -one_frame, player->getAllAnnotations());
        player->setAllAnnotations(annotations);
        edit_clear_redo(ui);

        updateTimeline(timeline, ui, true);
        toOtioFile(timeline, ui);

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Frame/Cut", time);
#endif
    }

    // Works with .otioz
    void edit_frame_paste_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Paste a Frame.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player || copiedFrames.empty())
            return;

        const OTIO_NS::RationalTime time = getTime(player);

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        const auto tracks = timeline->tracks()->children();

        double videoRate = 0.0, sampleRate = 0.0;
        getCopiedFrameRates(videoRate, sampleRate);

        TimeRange timeRange;
        sanitizeVideoAndAudioRates(timeline, timeRange, videoRate, sampleRate);

        const RationalTime scaledTime = time.rescaled_to(videoRate);
        const TimeRange range(scaledTime, RationalTime(1.0, videoRate));

        for (auto& frame : copiedFrames)
        {
            auto track = trackAt(tracks, frame.trackIndex);
            if (!track || track->kind() != frame.kind)
                continue;

            auto item = dynamic_cast<Item*>(frame.item->clone());
            if (!item)
                continue;

            const auto rate = track->trimmed_range().duration().rate();
            TimeRange rescaledRange = range;
            if (rate > range.duration().rate())
            {
                rescaledRange = TimeRange(
                    range.start_time().rescaled_to(rate),
                    range.duration().rescaled_to(rate));
            }

            OTIO_NS::ErrorStatus errorStatus;
            OTIO_NS::algo::overwrite(
                item, track, rescaledRange, true, nullptr, &errorStatus);
            if (OTIO_NS::is_error(errorStatus))
            {
                /* xgettext:c++-format */
                std::string err =
                    string::Format(_("Could not paste {0}.  Error {1}."))
                        .arg(track->kind())
                        .arg(errorStatus.full_description);
                LOG_ERROR(err);
            }
            frame.item = item;
        }

        edit_clear_redo(ui);

        updateTimeline(timeline, ui, true);
        toOtioFile(timeline, ui);

        panel::redrawThumbnails();

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Frame/Paste", time);
#endif
    }

    void edit_frame_insert_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Insert a Cut or Copied Frame.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player || copiedFrames.empty())
            return;

        const OTIO_NS::RationalTime time = getTime(player);

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        const auto tracks = timeline->tracks()->children();

        double videoRate = 0.0, sampleRate = 0.0;
        getCopiedFrameRates(videoRate, sampleRate);
        if (videoRate <= 0.0)
            videoRate = time.rate(); // only audio frames were copied.

        const RationalTime scaledTime = time.rescaled_to(videoRate);

        for (auto& frame : copiedFrames)
        {
            auto track = trackAt(tracks, frame.trackIndex);
            if (!track || track->kind() != frame.kind)
                continue;

            auto item = dynamic_cast<Item*>(frame.item->clone());
            if (!item)
                continue;

            mrv::algo::insert(item, track, scaledTime);
            frame.item = item;
        }

        const RationalTime one_frame(1.0, scaledTime.rate());
        auto annotations = offsetAnnotations(
            scaledTime, one_frame, player->getAllAnnotations());
        player->setAllAnnotations(annotations);

        edit_clear_redo(ui);

        updateTimeline(timeline, ui, true);
        toOtioFile(timeline, ui);

        panel::redrawThumbnails();

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Frame/Insert", time);
#endif
    }

    // Works with .otioz
    void edit_time_slice_clip_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(
                ui, _("Slice the timeline at the current time.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const OTIO_NS::RationalTime time = getTime(player);
        auto itemIndices = ui->uiTimeline->getSelectedItems();

        const size_t undoSize = undoBuffer.size();
        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        const auto tracks = getTracks(timeline);

        OTIO_NS::ErrorStatus errorStatus;
        const auto selected = getSelectedItems(timeline, itemIndices);

        bool sliced = false;
        for (auto track : tracks)
        {
            auto item =
                dynamic_cast<Item*>(track->child_at_time(time, &errorStatus).value);
            if (!item)
                continue;

            // If there is a selection, only slice the selected items.
            if (!selected.empty() &&
                std::find(selected.begin(), selected.end(), item) ==
                    selected.end())
                continue;

            const auto cut_range = item->trimmed_range_in_parent().value();

            // For slicing, if we slice at the same point of another slice,
            // we may get an useless undo.  We avoid it.
            if (cut_range.start_time() == time ||
                cut_range.end_time_exclusive() == time)
                continue;

            sliced = true;
            OTIO_NS::algo::slice(track, time);
        }

        // If we sliced on the start or end of all clips, we don't need to
        // store the undo.
        if (!sliced)
            discardUndo(undoSize, ui);

        edit_clear_redo(ui);

#ifdef MRV2_NETWORK
        Message message;
        message["command"] = "Timeline/Set Selected Items";
        message["value"] = itemIndices;
        tcp->pushMessage(message);

        tcp->pushMessage("Edit/Time/Slice", time);
#endif

        updateTimeline(timeline, ui, true);
        toOtioFile(timeline, ui);
    }

    void edit_time_remove_clip_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Remove clip(s) at the current time.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const OTIO_NS::RationalTime time = getTime(player);

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        const auto tracks = getTracks(timeline);

        // Adjust time by almost half a frame to avoid rounding issues
        // in the audio tracks.
        const auto half_frame = RationalTime(0.4, time.rate());
        const auto trackTime = time + half_frame;

        for (auto track : tracks)
            OTIO_NS::algo::remove(track, trackTime, false);

        updateTimeline(timeline, ui, true);

        player = ui->uiView->getTimelinePlayer();

        auto annotations =
            removeAnnotations(player->timeRange(), player->getAllAnnotations());

        player->setAllAnnotations(annotations);

        ui->uiTimeline->setTimelinePlayer(player);

        toOtioFile(timeline, ui);

        edit_clear_redo(ui);

        panel::redrawThumbnails();

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Time/Remove", time);
#endif
    }

    namespace
    {
        bool ensureAudioTrack(
            OTIO_NS::Timeline* timeline,
            std::vector<Composition*>& compositions)
        {
            if (hasTrackOfKind(compositions, Track::Kind::audio))
                return false;

            // Append a new audio track
            appendChild(
                timeline->tracks(),
                new Track("Audio", std::nullopt, Track::Kind::audio));

            compositions = getTracks(timeline);
            return true;
        }

        //! Insert a gap in all tracks of a kind, using the first video item
        //! at the current time as reference.
        //!
        //! \param onlyClips only use video clips (not gaps) as reference.
        void insertGapsAtCurrentTime(
            ViewerUI* ui, const std::string& kind, bool onlyClips,
            [[maybe_unused]] const char* tcpCommand)
        {
            auto player = ui->uiView->getTimelinePlayer();
            if (!player)
                return;

            const RationalTime time = getTime(player);

            // Look for the reference item first, so we don't store an undo
            // when there is nothing to do.
            if (!findFirstVideoItem(getTracks(player), time, onlyClips))
                return;

            edit_store_undo(player, ui);

            auto timeline = editableTimeline(player);
            if (!timeline)
                return;

            // Get the item again, as the timeline changed in the undo.
            auto compositions = getTracks(timeline);
            auto item = findFirstVideoItem(compositions, time, onlyClips);
            if (!item)
                return;

            const auto itemRange = item->trimmed_range();
            const auto range = item->trimmed_range_in_parent().value();

            // Check if no audio tracks.  If that's the case, add one audio
            // track.
            bool modified = false;
            if (kind == Track::Kind::audio)
                modified = ensureAudioTrack(timeline, compositions);

            OTIO_NS::ErrorStatus errorStatus;
            for (auto track : filterTracks(compositions, kind))
            {
                const auto rate = track->trimmed_range().duration().rate();

                const TimeRange rangeInTrack(
                    range.start_time().rescaled_to(rate),
                    range.duration().rescaled_to(rate));

                auto existing = dynamic_cast<Item*>(
                    track->child_at_time(time, &errorStatus).value);

                // If already a gap in the range, skip it.
                if (existing && dynamic_cast<Gap*>(existing) &&
                    existing->trimmed_range_in_parent().value() == rangeInTrack)
                    continue;

                modified = true;

                const int index = existing ? track->index_of_child(existing) : -1;
                const TimeRange gapRange(
                    itemRange.start_time().rescaled_to(rate),
                    itemRange.duration().rescaled_to(rate));
                insertOrAppendChild(track, index, new Gap(gapRange));
            }

            updateTimeline(timeline, ui, true);
            toOtioFile(timeline, ui);

            if (modified)
                edit_clear_redo(ui);

            panel::redrawThumbnails();

#ifdef MRV2_NETWORK
            tcp->pushMessage(tcpCommand, time);
#endif
        }

        //! Remove the child of type T at the current time, in all tracks of
        //! a kind.
        template <typename T>
        void removeChildAtCurrentTime(
            ViewerUI* ui, const std::string& kind,
            [[maybe_unused]] const char* tcpCommand)
        {
            auto player = ui->uiView->getTimelinePlayer();
            if (!player)
                return;

            const RationalTime time = getTime(player);

            edit_store_undo(player, ui);

            auto timeline = editableTimeline(player);
            if (!timeline)
                return;

            bool modified = false;
            OTIO_NS::ErrorStatus errorStatus;
            for (auto track : filterTracks(getTracks(timeline), kind))
            {
                auto child =
                    dynamic_cast<T*>(track->child_at_time(time, &errorStatus).value);
                if (!child)
                    continue;

                const int index = track->index_of_child(child);
                if (index < 0 ||
                    static_cast<size_t>(index) >= track->children().size())
                    continue;

                modified = true;
                track->remove_child(index);
            }

            updateTimeline(timeline, ui, true);
            toOtioFile(timeline, ui);

            if (modified)
                edit_clear_redo(ui);

            panel::redrawThumbnails();

#ifdef MRV2_NETWORK
            tcp->pushMessage(tcpCommand, time);
#endif
        }
    } // anonymous namespace

    void edit_time_insert_audio_clip(ViewerUI* ui, const std::string& audioFile)
    {
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const OTIO_NS::RationalTime time = getTime(player);

        // Find the first video clip at the current time, before storing the
        // undo.
        if (!findFirstVideoItem(getTracks(player), time, true))
            return;

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        // Get the clip again, as the timeline changed in the undo.
        auto compositions = getTracks(timeline);
        auto clip = findFirstVideoItem(compositions, time, true);
        if (!clip)
            return;

        const auto range = clip->trimmed_range_in_parent().value();

        // Check if no audio tracks.  If that's the case, add one audio track
        bool modified = ensureAudioTrack(timeline, compositions);
        const bool refreshMedia = modified;

        tl::file::Path audioPath(audioFile);
        auto context = App::app->getContext();
        auto ioSystem = context->getSystem<io::ReadSystem>();

        OTIO_NS::ErrorStatus errorStatus;
        for (auto track : filterTracks(compositions, Track::Kind::audio))
        {
            const auto sampleRate = track->trimmed_range().duration().rate();

            const TimeRange rangeInTrack(
                range.start_time().rescaled_to(sampleRate),
                range.duration().rescaled_to(sampleRate));

            auto audioItem = dynamic_cast<Item*>(
                track->child_at_time(time, &errorStatus).value);

            // Skip tracks that already have an item covering the clip.
            if (audioItem &&
                audioItem->trimmed_range_in_parent().value() == rangeInTrack)
                continue;

            const int audioIndex =
                audioItem ? track->index_of_child(audioItem) : -1;

            const timeline::Options options;
            auto read = ioSystem->audioRead(audioPath, options.ioOptions);
            if (!read)
                continue;

            const auto info = read->getInfo().get();
            if (!info.audio.isValid())
                continue;

            auto audioClip = new Clip;
            audioClip->set_source_range(info.audioTime);
            audioClip->set_media_reference(
                new OTIO_NS::ExternalReference(audioPath.get(), info.audioTime));

            insertOrAppendChild(track, audioIndex, audioClip);

            modified = true;
            break;
        }

        updateTimeline(timeline, ui, true);
        toOtioFile(timeline, ui);

        if (modified)
        {
            edit_clear_redo(ui);

            if (refreshMedia)
                refresh_media_cb(nullptr, ui);
        }

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Time/Audio Clip/Insert", audioFile);
#endif
    }

    void edit_time_insert_audio_clip_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Insert audio clip at the current time.")))
            return;

#ifndef __EMSCRIPTEN__
        std::string audioFile = open_audio_file(nullptr);
        if (audioFile.empty())
            return;
        edit_time_insert_audio_clip(ui, audioFile);
#endif
    }

    void edit_time_insert_audio_gap_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(
                ui, _("Insert audio gap(s) at the current time.")))
            return;

        insertGapsAtCurrentTime(
            ui, Track::Kind::audio, false, "Edit/Time/Audio Gap/Insert");
    }

    void edit_time_remove_audio_clip_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(
                ui, _("Remove audio clips at the current time.")))
            return;

        removeChildAtCurrentTime<Clip>(
            ui, Track::Kind::audio, "Edit/Time/Audio Clip/Remove");
    }

    void edit_time_remove_audio_gap_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(
                ui, _("Remove audio gap(s) at the current time.")))
            return;

        removeChildAtCurrentTime<Gap>(
            ui, Track::Kind::audio, "Edit/Time/Audio Gap/Remove");
    }

    void edit_time_insert_video_gap_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Insert video gap(s) at current time.")))
            return;

        insertGapsAtCurrentTime(
            ui, Track::Kind::video, true, "Edit/Time/Video Gap/Insert");
    }

    void edit_time_remove_video_gap_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Remove video gap(s) at current time.")))
            return;

        removeChildAtCurrentTime<Gap>(
            ui, Track::Kind::video, "Edit/Video Gap/Remove");
    }

    void edit_selected_remove_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Remove selected items.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const OTIO_NS::RationalTime time = getTime(player);
        auto itemIndices = ui->uiTimeline->getSelectedItems();
        auto transitionIndices = ui->uiTimeline->getSelectedTransitions();

        const size_t undoSize = undoBuffer.size();
        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        auto compositions = getTracks(timeline);

        // Gather the selected items and transitions.
        std::set<const OTIO_NS::Composable*> selected;
        for (auto item : getSelectedItems(timeline, itemIndices))
        {
            if (item)
                selected.insert(item);
        }
        for (auto transition :
             getSelectedTransitions(timeline, transitionIndices))
        {
            if (transition)
                selected.insert(transition);
        }

        // Remove them from the tracks, from last to first so the indices
        // stay valid.
        bool modified = false;
        for (auto composition : compositions)
        {
            auto track = dynamic_cast<Track*>(composition);
            if (!track)
                continue;

            for (int i = static_cast<int>(track->children().size()) - 1; i >= 0;
                 --i)
            {
                if (selected.count(track->children()[i].value))
                {
                    track->remove_child(i);
                    modified = true;
                }
            }
        }

        if (!modified)
        {
            discardUndo(undoSize, ui);
            return;
        }

        updateTimeline(timeline, ui, true);
        toOtioFile(timeline, ui);

        edit_clear_redo(ui);

        panel::redrawThumbnails();

#ifdef MRV2_NETWORK
        Message message;
        message["command"] = "Timeline/Set Selected Items";
        message["value"] = itemIndices;
        tcp->pushMessage(message);

        message["command"] = "Timeline/Set Selected Transitions";
        message["value"] = transitionIndices;
        tcp->pushMessage(message);

        tcp->pushMessage("Edit/Selected/Remove", time);
#endif
    }

    //! Menu function to add a video track.
    void edit_add_video_track_above_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Add a new video track above.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        // Append a new video track
        appendChild(
            timeline->tracks(),
            new Track("Video", std::nullopt, Track::Kind::video));

        updateTimeline(timeline, ui, false);
        toOtioFile(timeline, ui);

        ui->uiTimeline->frameView();

        edit_clear_redo(ui);

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Tracks/Add Video Track Above", 1);
#endif
    }

    //! Menu function to add an audio track.
    void edit_add_audio_track_above_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Add a new audio track above.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        auto stack = timeline->tracks();
        stack->insert_child(0,
                            new Track("Audio", std::nullopt,
                                      Track::Kind::audio));


        updateTimeline(timeline, ui, false);
        toOtioFile(timeline, ui);

        edit_clear_redo(ui);

        ui->uiTimeline->frameView();

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Tracks/Add Audio Track Above", 1);
#endif
    }

    //! Menu function to prepend a video track.
    void edit_add_video_track_below_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Add a new video track below.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        // Append a new video track
        auto stack = timeline->tracks();
        stack->insert_child(0, new Track("Video", std::nullopt,
                                         Track::Kind::video));

        updateTimeline(timeline, ui, false);
        toOtioFile(timeline, ui);

        ui->uiTimeline->frameView();

        edit_clear_redo(ui);

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Tracks/Add Video Track Below", 1);
#endif
    }

    //! Menu function to add an audio track.
    void edit_add_audio_track_below_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Add a new audio track below.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        // Append a new audio track
        appendChild(
            timeline->tracks(),
            new Track("Audio", std::nullopt, Track::Kind::audio));

        updateTimeline(timeline, ui, false);
        toOtioFile(timeline, ui);

        edit_clear_redo(ui);

        ui->uiTimeline->frameView();

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Tracks/Add Audio Track Below", 1);
#endif
    }

    void _addTransition(const OTIO_NS::Item* left, const OTIO_NS::Item* right)
    {
        if (!left || !right)
            return;

        auto track = left->parent();
        if (!track || track != right->parent())
        {
            LOG_ERROR(_("Items selected must be on the same track."));
            return;
        }

        auto left_range = left->trimmed_range_in_parent().value();
        auto right_range = right->trimmed_range_in_parent().value();
        if (left_range.start_time() > right_range.start_time())
        {
            std::swap(left, right);
            std::swap(left_range, right_range);
        }

        if (left_range.end_time_exclusive() != right_range.start_time())
        {
            /* xgettext:c++-format */
            std::string err =
                string::Format(
                    _("Items selected must be contiguous on the track. "
                      "Left {0}.  Right {1}."))
                    .arg(left_range)
                    .arg(right_range);
            LOG_ERROR(err);
            return;
        }

        const int left_index = track->index_of_child(left);
        if (left_index < 0 ||
            static_cast<size_t>(left_index) >= track->children().size())
        {
            throw std::runtime_error("Internal error: left item not in track!");
        }

        const int right_index = track->index_of_child(right);
        if (right_index < 0 ||
            static_cast<size_t>(right_index) >= track->children().size())
        {
            throw std::runtime_error("Internal error: right item not in track!");
        }

        const double left_rate = left_range.duration().rate();
        const double right_rate = right_range.duration().rate();

        auto in_offset = RationalTime(
            std::max(1.0, left_range.duration().value() / 2.0), left_rate);
        auto out_offset = RationalTime(
            std::max(1.0, right_range.duration().value() / 2.0), right_rate);

        auto transition =
            new Transition("Dissolve",
                           "SMPTE_Dissolve", in_offset, out_offset);
        track->insert_child(left_index + 1, transition);
    }

    void edit_selected_add_transition_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(
                ui,
                _("Add transition between 2 or 4 selected and contiguous "
                  "items.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        auto itemIndices = ui->uiTimeline->getSelectedItems();
        if (itemIndices.size() != 2 && itemIndices.size() != 4)
        {
            /* xgettext:c++-format */
            std::string err =
                string::Format(_("Please select two or four contiguous items.  "
                                 "Selected {0}."))
                    .arg(itemIndices.size());
            LOG_ERROR(err);
            return;
        }


        const size_t undoSize = undoBuffer.size();
        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        const auto selection = getSelectedItems(timeline, itemIndices);
        if (std::any_of(
                selection.begin(), selection.end(),
                [](const Item* item) { return item == nullptr; }))
        {
            LOG_ERROR("Selection has items that cannot have transitions.");
            discardUndo(undoSize, ui);
            return;
        }

        if (selection.size() == 2)
        {
            _addTransition(selection[0], selection[1]);
        }
        else
        {
            const Item* left_video = nullptr;
            const Item* right_video = nullptr;
            const Item* left_audio = nullptr;
            const Item* right_audio = nullptr;
            for (auto item : selection)
            {
                auto track = dynamic_cast<Track*>(item->parent());
                if (!track)
                    continue;

                if (track->kind() == Track::Kind::video)
                {
                    if (!left_video)
                        left_video = item;
                    else
                        right_video = item;
                }
                else if (track->kind() == Track::Kind::audio)
                {
                    if (!left_audio)
                        left_audio = item;
                    else
                        right_audio = item;
                }
            }

            if (!left_video || !right_video)
            {
                LOG_ERROR(_("Please select two contiguous video clips."));
                return;
            }

            if (!left_audio || !right_audio)
            {
                LOG_ERROR(_("Please select two contiguous audio clips."));
                return;
            }

            _addTransition(left_video, right_video);
            _addTransition(left_audio, right_audio);
        }

        const auto time = getTime(player);
        updateTimeline(timeline, ui, false);
        toOtioFile(timeline, ui);

#ifdef MRV2_NETWORK
        Message message;
        message["command"] = "Timeline/Set Selected Items";
        message["value"] = itemIndices;
        tcp->pushMessage(message);

        tcp->pushMessage("Edit/Selected/Add Transition", time);
#endif

        set_edit_mode_cb(EditMode::kFull, ui);
    }

    namespace
    {
        //! Restore the timeline and annotations stored in an undo or redo
        //! buffer.
        bool restoreFromBuffer(
            const UndoRedo& buffer, TimelinePlayer* player, ViewerUI* ui)
        {
            const auto otioTimeline = createTimelineFromString(buffer.json);
            if (!otioTimeline)
                return false;

            OTIO_NS::SerializableObject::Retainer<Timeline> timeline(
                otioTimeline);

            player->setAllAnnotations(buffer.annotations);
            updateTimeline(timeline, ui, true);

            toOtioFile(timeline, ui);

            panel::redrawThumbnails();
            return true;
        }
    } // anonymous namespace

    void edit_undo_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Undo Last Edit Operation.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player || undoBuffer.empty())
            return;

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Undo", 0);
#endif

        const auto buffer = undoBuffer.back();
        undoBuffer.pop_back();
        if (undoBuffer.empty())
        {
            ui->uiUndoEdit->deactivate();
            ui->uiUndoEdit->bind_image(MRV2_LOAD_SVG(Undo_deactive));
        }

        if (!switchToEDL(buffer.fileName))
            return;

        // We must get player again, as we might have changed clips.
        player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        edit_store_redo(player, ui);

        restoreFromBuffer(buffer, player, ui);
    }

    void edit_redo_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(ui, _("Redo Last Edit Operation.")))
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player || redoBuffer.empty())
            return;

#ifdef MRV2_NETWORK
        tcp->pushMessage("Edit/Redo", 0);
#endif

        const auto buffer = redoBuffer.back();
        redoBuffer.pop_back();
        if (redoBuffer.empty())
        {
            ui->uiRedoEdit->deactivate();
            ui->uiRedoEdit->bind_image(MRV2_LOAD_SVG(Redo_deactive));
        }

        if (!switchToEDL(buffer.fileName))
            return;

        // We must get player again, as we might have changed clips.
        player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        edit_store_undo(player, ui);

        auto currentTimeline = player->getTimeline();
        const bool refreshCache =
            currentTimeline && hasEmptyTracks(currentTimeline->tracks());

        if (!restoreFromBuffer(buffer, player, ui))
            return;

        if (refreshCache)
            refresh_file_cache_cb(nullptr, ui);
    }

    void shiftAnnotations(
        const OTIO_NS::TimeRange& range, const OTIO_NS::RationalTime& insertTime,
        const bool previous, ViewerUI* ui)
    {
        auto view = ui->uiView;
        auto player = view->getTimelinePlayer();
        if (!player)
            return;

        // First, deep copy the annotations.
        auto annotations = deepCopyAnnotations(player->getAllAnnotations());

        // Then, adjust the annotations within the range and store the
        // annotations that are out of range and should be skipped.
        std::set<std::shared_ptr<draw::Annotation> > skipAnnotations;
        const auto& startTime = range.start_time();
        const auto& rangeDuration = range.duration();
        for (auto& annotation : annotations)
        {
            if (annotation->allFrames)
                continue;

            if (previous)
            {
                if (annotation->time <= range.start_time() ||
                    annotation->time >= insertTime)
                {
                    skipAnnotations.insert(annotation);
                }
                else if (range.contains(annotation->time))
                {
                    const auto offset = annotation->time - startTime;
                    annotation->time = insertTime + offset - rangeDuration;
                    skipAnnotations.insert(annotation);
                }
            }
            else if (range.contains(annotation->time))
            {
                const auto offset = annotation->time - startTime;
                annotation->time = insertTime + offset;
                skipAnnotations.insert(annotation);
            }
        }

        // Finally, shift the other annotations.
        const auto endTime = range.end_time_exclusive();
        for (auto& annotation : annotations)
        {
            if (annotation->allFrames || skipAnnotations.count(annotation))
                continue;

            if (previous)
            {
                annotation->time -= rangeDuration;
            }
            else if (
                annotation->time >= insertTime && annotation->time < endTime)
            {
                annotation->time += rangeDuration;
            }
        }

        player->setAllAnnotations(annotations);

        App::unsaved_edits = true;
        ui->uiMain->update_title_bar();

        view->redraw();
    }

    OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>
    createEmptyTimeline(ViewerUI* ui)
    {
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline =
            new OTIO_NS::Timeline("EDL");

        auto stack = new OTIO_NS::Stack;
        appendChild(
            stack, new Track("Video", std::nullopt, Track::Kind::video));

        otioTimeline->set_tracks(stack);

        return otioTimeline;
    }

    void create_new_timeline_cb(
        ViewerUI* ui, const std::optional<OTIO_NS::RationalTime> startTimeOpt)
    {
        const std::string file = otioFilename(ui);

        OTIO_NS::ErrorStatus errorStatus;
        auto timeline = createEmptyTimeline(ui);
        timeline->set_global_start_time(startTimeOpt);
        timeline->to_json_file(file, &errorStatus);

        const bool failed = OTIO_NS::is_error(errorStatus);
        if (!failed)
            App::app->open(file);

#ifdef MRV2_NETWORK
        tcp->unlock();
#endif

        if (failed)
        {
            /* xgettext:c++-format */
            std::string error =
                string::Format(_("Could not save .otio file: {0}"))
                    .arg(errorStatus.full_description);
            throw std::runtime_error(error);
        }
    }

    void save_timeline_to_disk(
        OTIO_NS::Timeline* timeline, const std::string& otioFile,
        bool makeRelativePaths)
    {
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> out(
            duplicateTimeline(timeline));
        if (!out)
            return;

        makePathsAbsolute(out, App::ui);
        if (makeRelativePaths)
            makePathsRelative(out->tracks(), otioFile);

        OTIO_NS::ErrorStatus errorStatus;
        out->to_json_file(otioFile, &errorStatus);
        if (OTIO_NS::is_error(errorStatus))
        {
            /* xgettext:c++-format */
            std::string err = string::Format(_("Error saving {0}. {1}"))
                                  .arg(otioFile)
                                  .arg(errorStatus.full_description);
            LOG_ERROR(err);
        }
        else
        {
            App::unsaved_edits = false;
        }
    }

    void save_timeline_to_disk(const std::string& otioFile)
    {
        ViewerUI* ui = App::ui;
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        auto model = App::app->filesModel();
        auto Aitem = model->observeA()->get();
        if (!Aitem)
            return;

        const bool makeRelativePaths = file::isTemporaryEDL(Aitem->path);

        auto timeline = player->getTimeline();
        if (!timeline)
            return;

        if (timeline->duration().value() <= 0.0)
        {
            LOG_ERROR(_("Empty EDL file.  Not saving."));
            return;
        }

        save_timeline_to_disk(timeline, otioFile, makeRelativePaths);
    }

    void save_timeline_to_disk_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        if (handleFocusEvent(
                ui, _("Save the current timeline as an .otio file.")))
            return;

#ifndef __EMSCRIPTEN__
        auto otioFile = save_otio(nullptr);
        if (otioFile.empty())
            return;

        save_timeline_to_disk(otioFile);
#endif
    }

    void add_clip_to_new_timeline_cb(
        const int index, const std::optional<OTIO_NS::RationalTime> startTime,
        ViewerUI* ui)
    {
        create_new_timeline_cb(ui, startTime);
        add_clip_to_timeline_cb(index, ui);
        panel::redrawThumbnails();
    }

    namespace
    {
        //! Append a gap to a track, so it is at least as long as startTime.
        void padTrack(Track* track, const RationalTime& startTime)
        {
            const auto duration = startTime - track->duration();
            if (duration.value() <= 0.0)
                return;

            const TimeRange gapRange(RationalTime(0.0, duration.rate()), duration);
            appendChild(track, new Gap(gapRange));
        }

        //! Return the i-th track of a kind of the timeline, adding a new
        //! track if the timeline does not have that many.
        Track* getOrAddTrack(
            OTIO_NS::Timeline* timeline, const std::string& kind, size_t i)
        {
            const bool isVideo = kind == Track::Kind::video;
            auto tracks =
                isVideo ? timeline->video_tracks() : timeline->audio_tracks();
            if (i < tracks.size())
                return tracks[i];

            auto track = new Track(isVideo ? "Video" : "Audio", std::nullopt, kind);
            appendChild(timeline->tracks(), track);
            return track;
        }

        //! Append to a track a copy of the items of a source track that are
        //! inside the in / out range.
        //!
        //! The use of toVideoMediaTime instead of toAudioMediaTime is not a
        //! typo, it also is used for the audio tracks.
        void appendItemsInRange(
            Track* track, const Track* sourceTrack, const TimeRange& inOutRange,
            const TimeRange& timeRange, const RationalTime& globalStartTime)
        {
            double rate = std::max(
                track->duration().rate(), sourceTrack->duration().rate());

            for (const auto& child : sourceTrack->children())
            {
                // Transitions are not copied.
                auto srcItem = dynamic_cast<Item*>(child.value);
                if (!srcItem)
                    continue;

                const auto itemTrackRange =
                    srcItem->trimmed_range_in_parent().value();
                const auto itemRange = srcItem->trimmed_range();
                rate = std::max(rate, itemRange.duration().rate());

                const TimeRange inOut(
                    inOutRange.start_time().rescaled_to(rate),
                    inOutRange.duration().rescaled_to(rate));
                const TimeRange globalRange(
                    itemTrackRange.start_time().rescaled_to(rate) +
                        globalStartTime.rescaled_to(rate),
                    itemTrackRange.duration().rescaled_to(rate));

                if (!inOut.intersects(globalRange))
                    continue;

                auto item = dynamic_cast<Item*>(child->clone());
                if (!item)
                    continue;

                // Set local clip start and duration.
                auto startTime = itemRange.start_time().rescaled_to(rate);
                auto duration = itemRange.duration().rescaled_to(rate);

                // If user changed the in point, adjust start time.
                if (inOut.start_time() > timeRange.start_time().rescaled_to(rate))
                {
                    // Calculate the in / out points in clip space.
                    startTime = timeline::toVideoMediaTime(
                        inOut.start_time(), globalRange, itemRange, rate);
                    auto endTime = timeline::toVideoMediaTime(
                        inOut.end_time_exclusive(), globalRange, itemRange,
                        rate);

                    // Clamp the in / out points to item range
                    if (startTime < itemRange.start_time())
                        startTime = itemRange.start_time();
                    if (endTime > itemRange.end_time_exclusive())
                        endTime = itemRange.end_time_exclusive();
                    duration = endTime - startTime;
                }

                // If user changed the out point, adjust duration.
                if (inOut.duration() < duration)
                    duration = inOut.duration();

                item->set_source_range(TimeRange(startTime, duration));
                appendChild(track, item);
            }
        }
    } // anonymous namespace

    void addTimelineToEDL(
        OTIO_NS::Timeline* destTimeline, const OTIO_NS::Timeline* sourceTimeline,
        const TimeRange& inOutRange, const TimeRange& timeRange)
    {
        auto globalStartTime =
            RationalTime(0.0, sourceTimeline->duration().rate());
        const auto startTimeOpt = sourceTimeline->global_start_time();
        if (startTimeOpt.has_value())
            globalStartTime = startTimeOpt.value();

        const auto sourceVideoTracks = sourceTimeline->video_tracks();
        const auto sourceAudioTracks = sourceTimeline->audio_tracks();

        // The new clips start after the longest of the video tracks.
        auto destStartTime = time::invalidTime;
        for (auto track : destTimeline->video_tracks())
        {
            if (!track)
                continue; // should never happen
            const auto duration = track->trimmed_range().duration();
            if (duration > destStartTime)
                destStartTime = duration;
        }

        if (destStartTime.strictly_equal(time::invalidTime))
            destStartTime = RationalTime(0.0, 24.0);

        // Append video tracks.  If a track is shorter than the start time,
        // a gap fills the difference.
        for (size_t i = 0; i < sourceVideoTracks.size(); ++i)
        {
            auto track = getOrAddTrack(destTimeline, Track::Kind::video, i);
            padTrack(track, destStartTime);
            appendItemsInRange(
                track, sourceVideoTracks[i], inOutRange, timeRange,
                globalStartTime);
        }

        // Append audio tracks.
        if (sourceAudioTracks.empty())
        {
            // Audio tracks are usually shorter than video ones, so fill them.
            for (auto track : destTimeline->audio_tracks())
                padTrack(track, destStartTime);
            return;
        }

        for (size_t i = 0; i < sourceAudioTracks.size(); ++i)
        {
            auto track = getOrAddTrack(destTimeline, Track::Kind::audio, i);
            padTrack(track, destStartTime);
            appendItemsInRange(
                track, sourceAudioTracks[i], inOutRange, timeRange,
                globalStartTime);
        }
    }

    void addClipToTimeline(
        const int sourceIndex, const int destIndex,
        OTIO_NS::Timeline* destTimeline, ViewerUI* ui)
    {
        auto model = App::app->filesModel();
        auto numFiles = model->observeFiles()->getSize();

        if (sourceIndex < 0 || sourceIndex >= numFiles)
        {
            LOG_ERROR(
                "Source index out of range" << sourceIndex
                                            << " max=" << numFiles);
            return;
        }
        if (destIndex < 0 || destIndex >= numFiles)
        {
            LOG_ERROR(
                "Destination index out of range" << destIndex
                                                 << " max=" << numFiles);
            return;
        }

        model->setA(sourceIndex);
        auto sourceItem = model->observeA()->get();
        if (!sourceItem)
            return;

        auto inOutRange = sourceItem->inOutRange;
        auto timeRange = sourceItem->timeRange;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        auto timeline = player->getTimeline();
        if (!timeline)
        {
            LOG_ERROR("No timeline in player");
            return;
        }

        // Make a copy of the timeline, so we don't modify the original in
        // place.
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> sourceTimeline(
            duplicateTimeline(timeline));
        if (!sourceTimeline)
            return;

        makePathsAbsolute(sourceTimeline, ui);

        model->setA(destIndex);

        addTimelineToEDL(destTimeline, sourceTimeline, inOutRange, timeRange);
    }

    void add_clip_to_timeline_cb(const int index, ViewerUI* ui)
    {
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> destTimeline =
            player->getTimeline();
        if (!destTimeline)
            return;

        if (!verifySourceItem(index))
            return;

        auto model = App::app->filesModel();

        const auto sourceItems = model->observeFiles()->get();
        auto sourceItem = sourceItems[index];

        const auto destIndex = model->observeAIndex()->get();
        auto destItem = model->observeA()->get();
        if (!destItem)
        {
            LOG_ERROR(_("Destination file is invalid."));
            return;
        }

        // Handle dragging the clip to the timeline viewport or over another
        // clip.
        if (!file::isTemporaryEDL(destItem->path))
        {
            // 1. Create a new timeline containing the currently displayed
            //    clip (the 'A' item).
            add_clip_to_new_timeline_cb(
                destIndex, destTimeline->global_start_time(), ui);

            // 2. Append the dragged clip to this newly created timeline
            add_clip_to_timeline_cb(index, ui);
            return;
        }

#ifdef MRV2_NETWORK
        tcp->pushMessage("Add Clip to Timeline", index);
        tcp->lock();
#endif

        try
        {
            edit_store_undo(player, ui);

            destTimeline = editableTimeline(player);
            if (!destTimeline)
                throw std::runtime_error("Could not copy the timeline.");

            const auto timelineDuration = destTimeline->duration();

            double videoRate = 0.0;
            for (auto track : getTrackList(destTimeline->tracks()))
            {
                if (track->kind() == Track::Kind::video)
                    videoRate = std::max(
                        videoRate, track->trimmed_range().duration().rate());
            }
            if (videoRate == 0.0)
                videoRate = 24.0;

            auto annotations = addAnnotations(
                timelineDuration.rescaled_to(videoRate),
                player->getAllAnnotations(), sourceItem->inOutRange,
                sourceItem->annotations);

            addClipToTimeline(index, destIndex, destTimeline, ui);

            //
            // Sanity check on video and sample rate.
            //
            videoRate = 0.0;
            double sampleRate = 0.0;
            OTIO_NS::TimeRange timeRange;
            sanitizeVideoAndAudioRates(
                destTimeline, timeRange, videoRate, sampleRate);

            // The player might have changed when switching clips.
            player = ui->uiView->getTimelinePlayer();
            if (player)
                player->setAllAnnotations(annotations);

            updateTimeline(destTimeline, ui, false);
            toOtioFile(destTimeline, ui);
        }
        catch (const std::exception& e)
        {
            LOG_ERROR(e.what());
        }

#ifdef MRV2_NETWORK
        tcp->unlock();
#endif
        refresh_media_cb(nullptr, ui);

        // This is needed as frame rate might have changed with the
        // addition of a new clip at a different frame rate.
        player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;
        updateTimeline(player->getTimeline(), ui, false);
    }

    //! Move the annotations of a clip that changed tracks.  Annotations are
    //! not tied to a track, so the rest are left where they are.
    static void moveClipAnnotations(
        const OTIO_NS::TimeRange& range,
        const OTIO_NS::RationalTime& insertTime, ViewerUI* ui)
    {
        auto view = ui->uiView;
        auto player = view->getTimelinePlayer();
        if (!player)
            return;

        auto annotations = deepCopyAnnotations(player->getAllAnnotations());
        for (auto& annotation : annotations)
        {
            if (annotation->allFrames || !range.contains(annotation->time))
                continue;
            annotation->time =
                insertTime + (annotation->time - range.start_time());
        }
        player->setAllAnnotations(annotations);

        App::unsaved_edits = true;
        ui->uiMain->update_title_bar();

        view->redraw();
    }

    //! Associated items (like the audio of a video clip) are sent along with
    //! the clicked item.  An item can be both selected and associated with
    //! another selected item, so remove any duplicates.
    static std::vector<tl::timeline::MoveData>
    removeDuplicateMoves(const std::vector<tl::timeline::MoveData>& moves)
    {
        std::vector<tl::timeline::MoveData> out;
        for (const auto& move : moves)
        {
            const bool found = std::any_of(
                out.begin(), out.end(),
                [&move](const tl::timeline::MoveData& other)
                {
                    return other.type == move.type &&
                           other.fromTrack == move.fromTrack &&
                           other.fromOtioIndex == move.fromOtioIndex;
                });
            if (!found)
                out.push_back(move);
        }
        return out;
    }

    void edit_timeline_select(const std::vector<tl::timeline::MoveData>& moves,
                              ViewerUI* ui)
    {
        if (moves[0].type == tl::timeline::MoveType::Clip)
        {
            ui->uiTimeline->setSelectedItems(moves);
        }
        else
        {
            ui->uiTimeline->setSelectedTransitions(moves);
        }
    }

    void edit_move_clip_annotations(
        const std::vector<tl::timeline::MoveData>& allMoves, ViewerUI* ui)
    {
        const auto moves = removeDuplicateMoves(allMoves);
        if (moves.empty())
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
            return;

        ui->uiView->setTimelinePlayer(player);
        ui->uiTimeline->setTimelinePlayer(player);

#ifdef MRV2_NETWORK
        Message json;
        json["command"] = "EditMove";
        json["value"] = allMoves;
        tcp->pushMessage(json);
#endif

        if (isTrimMove(moves[0].type))
        {
            applyTrimMoves(moves, timeline);

            updateTimeline(timeline, ui, true);
            toOtioFile(timeline, ui);   // writes/updates EDL0x****.otio
            return;
        }

        // Perform the actual move in the new player (if it was an .otioz file)
        auto innerPlayer = player->player();
        if (moves[0].type == tl::timeline::MoveType::Clip)
        {
            auto innerTimeline = innerPlayer->getTimeline();
            auto otioTimeline =
                timeline::move(innerTimeline->getTimeline().value, moves);
            player->setTimeline(otioTimeline);
        }

        const auto tracks = timeline->tracks()->children();

        // AnnotationList are only shifted once per distinct move, no matter how
        // many (associated) video items travel together.
        std::vector<std::pair<TimeRange, RationalTime> > shiftedAnnotations;

        for (const auto& move : moves)
        {
            if (move.type == tl::timeline::MoveType::Transition)
            {
                auto transition = dynamic_cast<Transition*>(
                    childAt(trackAt(tracks, move.fromTrack), move.fromOtioIndex));
                if (!transition)
                {
                    LOG_ERROR("Invalid otio transition index");
                    continue;
                }
                if (move.in_offset.value() < 1.0 ||
                    move.out_offset.value() < 1.0)
                {
                    LOG_DEBUG(
                        "ORIG in_offset=" << transition->in_offset()
                                          << " out_offset="
                                          << transition->out_offset()
                                          << " NEW in_offset=" << move.in_offset
                                          << " out_offset=" << move.out_offset);
                    LOG_ERROR("Move offsets are invalid - Ignoring");
                    continue;
                }
                transition->set_in_offset(move.in_offset);
                transition->set_out_offset(move.out_offset);
                continue;
            }

            if (move.toIndex < 0 || move.toTrack < 0 ||
                move.toTrack >= tracks.size())
            {
                LOG_ERROR("Invalid TO track or index");
                continue;
            }
            if (move.fromIndex < 0 || move.fromTrack < 0 ||
                move.fromTrack >= tracks.size())
            {
                LOG_ERROR("Invalid FROM track or index");
                continue;
            }

            auto fromTrack = trackAt(tracks, move.fromTrack);
            if (!fromTrack || fromTrack->kind() != Track::Kind::video)
                continue;

            int toIndex = move.toOtioIndex;
            if (move.fromTrack == move.toTrack && move.fromIndex < move.toIndex)
                --toIndex;

            auto fromChild = childAt(fromTrack, move.fromOtioIndex);
            if (!fromChild)
            {
                LOG_ERROR("Invalid FROM otio index");
                continue;
            }
            auto fromItem = dynamic_cast<Item*>(fromChild);
            if (!fromItem)
            {
                LOG_ERROR(
                    "From track=" << move.fromTrack << " item=" << move.fromIndex
                                  << " otio=" << move.fromOtioIndex
                                  << " name=" << fromChild->name()
                                  << " not an item ");
                continue;
            }

            auto toTrack = trackAt(tracks, move.toTrack);
            if (!toTrack)
                continue;

            if (move.fromTrack != move.toTrack)
            {
                // The destination index is one past the last child when
                // dropping at the end of a track or on an empty one.
                const auto rate =
                    fromTrack->trimmed_range().duration().rate();
                const auto oldRange =
                    fromItem->trimmed_range_in_parent().value();

                RationalTime insertTime(0.0, rate);
                if (auto item = dynamic_cast<Item*>(
                        childAt(toTrack, move.toOtioIndex)))
                {
                    insertTime =
                        item->trimmed_range_in_parent().value().start_time();
                }
                else
                {
                    const auto& children = toTrack->children();
                    for (auto i = children.rbegin(); i != children.rend(); ++i)
                    {
                        if (auto last = dynamic_cast<Item*>(i->value))
                        {
                            insertTime = last->trimmed_range_in_parent()
                                             .value()
                                             .end_time_exclusive();
                            break;
                        }
                    }
                }

                moveClipAnnotations(
                    TimeRange(
                        oldRange.start_time().rescaled_to(rate),
                        oldRange.duration().rescaled_to(rate)),
                    insertTime.rescaled_to(rate), ui);
                continue;
            }

            auto toChild = childAt(toTrack, toIndex);
            if (!toChild)
            {
                LOG_ERROR("Invalid TO otio index");
                continue;
            }
            auto toItem = dynamic_cast<Item*>(toChild);
            if (!toItem)
            {
                LOG_ERROR(
                    "To track=" << move.toTrack << " item=" << toIndex
                                << " otio=" << move.toOtioIndex
                                << " name=" << toChild->name() << " not an item");
                continue;
            }

            const auto rate = fromTrack->trimmed_range().duration().rate();

            auto oldRange = fromItem->trimmed_range_in_parent().value();
            oldRange = TimeRange(
                oldRange.start_time().rescaled_to(rate),
                oldRange.duration().rescaled_to(rate));

            const auto insertRange = toItem->trimmed_range_in_parent().value();

            // toIndex is an otio index, so compare it with the otio index of
            // the item being moved.
            const bool previous = toIndex > move.fromOtioIndex;
            const RationalTime insertTime =
                (previous ? insertRange.end_time_exclusive()
                          : insertRange.start_time())
                    .rescaled_to(rate);

            //
            // Shift annotations
            //
            const auto shifted = std::make_pair(oldRange, insertTime);
            if (std::find(
                    shiftedAnnotations.begin(), shiftedAnnotations.end(),
                    shifted) == shiftedAnnotations.end())
            {
                shiftedAnnotations.push_back(shifted);
                shiftAnnotations(oldRange, insertTime, previous, ui);
            }
        }

        // Transition offsets were changed on the copy, so swap it in. Clip
        // moves already swapped in the result of timeline::move() above.
        if (moves[0].type == tl::timeline::MoveType::Transition)
            player->setTimeline(timeline);

        toOtioFile(player->getTimeline(), ui);   // writes/updates EDL0x****.otio

        // Refresh edit mode in case there are no transition tracks.
        set_edit_mode_cb(editMode, ui);
    }

    bool replaceClipPath(tl::file::Path clipPath, ViewerUI* ui)
    {
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return false;

        auto timeline = editableTimeline(player);
        if (!timeline)
        {
            LOG_ERROR("No timeline in player");
            return false;
        }

        const auto time = getTime(player);

        auto clip = dynamic_cast<Clip*>(
            findFirstVideoItem(getTracks(timeline), time, true));
        if (!clip)
            return false;

        auto media = clip->media_reference();
        if (auto ref = dynamic_cast<OTIO_NS::ExternalReference*>(media))
        {
            ref->set_target_url(clipPath.get());
        }
        else if (
            auto ref = dynamic_cast<OTIO_NS::ImageSequenceReference*>(media))
        {
            ref->set_target_url_base(clipPath.getDirectory());
            ref->set_name_prefix(clipPath.getBaseName());
        }
        else
        {
            LOG_ERROR(_("Unknown media reference"));
            return false;
        }

        makePathsAbsolute(timeline, ui);

        // setTimeline() would drop an .otioz bundle's reader; in that case
        // toOtioFile() reloads the media from the new file instead.
        if (!isOTIOZ())
            player->setTimeline(timeline);

        toOtioFile(timeline, ui);

        refresh_file_cache_cb(nullptr, ui);

        return true;
    }

    //! Get Active Tracks.
    bool getActiveTracks(
        std::vector<std::string>& tracks, std::vector<bool>& tracksActive,
        ViewerUI* ui)
    {
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return false;

        auto timeline = player->getTimeline();
        if (!timeline)
        {
            LOG_ERROR("No timeline in player");
            return false;
        }

        unsigned trackIndex = 0;
        for (auto composition : getTracks(timeline))
        {
            auto track = dynamic_cast<Track*>(composition);
            if (!track)
                continue;

            ++trackIndex;

            /* xgettext:c++-format */
            const std::string name = tl::string::Format(_("Track #{0} - {1}"))
                                         .arg(trackIndex)
                                         .arg(track->name());

            tracks.push_back(name);
            tracksActive.push_back(track->enabled());
        }

        return true;
    }

    bool toggleTrack(unsigned trackIndex, ViewerUI* ui)
    {
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return false;

        edit_store_undo(player, ui);

        auto timeline = editableTimeline(player);
        if (!timeline)
        {
            LOG_ERROR("No timeline in player");
            return false;
        }

        unsigned index = 0;
        for (auto composition : getTracks(timeline))
        {
            if (auto track = dynamic_cast<Track*>(composition))
            {
                bool enabled = track->enabled();
                if (trackIndex == index)
                    enabled = !enabled;
                track->set_enabled(enabled);
                ++index;
            }
        }

        makePathsAbsolute(timeline, ui);

        updateTimeline(timeline, ui, false);
        toOtioFile(timeline, ui);

        refresh_file_cache_cb(nullptr, ui);

        return true;
    }

    /// \@todo: REFACTOR THIS PLEASE
    EditMode editMode = EditMode::kTimeline;
    EditMode previousEditMode = EditMode::kTimeline;
    int editModeH = 32;
    const int kMinEditModeH = 32;

    namespace
    {
        // \@bug:
        // This mess is to work around macOS issues.  Unhiding TimelineGroup
        // should be enough to also unhide the timeline, but it seemed not
        // to work on macOS.
        void updateTimelineVisibility(ViewerUI* ui)
        {
            if (!ui->uiMain->visible())
                return;

            if (ui->uiBottomBar->visible())
            {
                if (!ui->uiTimelineGroup->visible())
                    ui->uiTimelineGroup->show();
                if (!ui->uiTimeline->visible())
                    ui->uiTimeline->show();
            }
            else
            {
                if (ui->uiTimeline->visible())
                    ui->uiTimeline->hide();
                if (ui->uiTimelineGroup->visible())
                    ui->uiTimelineGroup->hide();
            }
        }

        // \@note: We do a resize instead of a move_intersection as:
        //         it is faster and we must avoid collapsing the timeline group
        //         to 0 when going into presentation mode (we internally keep
        //         it as kMinEditModeH.
        void applyEditLayout(ViewerUI* ui, int viewGroupH, int newY, int H)
        {
            auto viewGroup = ui->uiViewGroup;
            auto timelineGroup = ui->uiTimelineGroup;

            viewGroup->resize(
                viewGroup->x(), viewGroup->y(), viewGroup->w(), viewGroupH);
            timelineGroup->resize(
                timelineGroup->x(), newY, timelineGroup->w(), H);

            viewGroup->layout();

            ui->uiTileGroup->init_sizes();

            ui->uiRegion->layout();

            ui->uiView->valid(0);
            ui->uiView->refresh();
            if (ui->uiTimeline->shown())
            {
                ui->uiTimeline->valid(0);
                ui->uiTimeline->refresh();
            }
            if (ui->uiSecondary && ui->uiSecondary->viewport())
            {
                auto view = ui->uiSecondary->viewport();
                view->valid(0);
                view->refresh();
            }

            // This is needed as XWayland and Wayland would leave traces of the
            // toolbar icons.
#ifndef __EMSCRIPTEN__
            if (desktop::XWayland() || desktop::Wayland())
                timelineGroup->redraw();
#endif
        }
    } // anonymous namespace

    void save_edit_mode_state(ViewerUI* ui)
    {
        int H = ui->uiTimelineGroup->h();

        if (!ui->uiBottomBar->visible())
        {
            editMode = EditMode::kNone;
        }
        else if (H > kMinEditModeH)
        {
            editMode = EditMode::kSaved;
            editModeH = H;
        }
        else
        {
            editMode = EditMode::kTimeline;
            editModeH = kMinEditModeH;
        }
    }

    void resize_edit_viewport_to_fit(ViewerUI* ui)
    {
        const int tileGroupY = ui->uiTileGroup->y();
        const int tileGroupH = ui->uiTileGroup->h();

        updateTimelineVisibility(ui);

        const int H = calculate_edit_viewport_size(ui);
        const int viewGroupH = tileGroupH - H; // max. viewport with timeline
        const int newY = tileGroupY + viewGroupH;

        applyEditLayout(ui, viewGroupH, newY, H);
    }

    int calculate_edit_viewport_size(ViewerUI* ui)
    {
        // Timeline's pixels_per_unit would get reset to 1 when timeline was
        // hidden, so we use the view's.
        const float pixels_unit = ui->uiView->pixels_per_unit();

        // Sanity check... make sure we don't go bigger than the max.
        const int tileH = ui->uiTileGroup->h();

        int H = kMinEditModeH; // timeline height
        if (editMode == EditMode::kTimeline)
            return H;
        else if (editMode == EditMode::kSaved)
            return editModeH;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return H;

        int W = ui->uiTimeline->w();

        // Shift the view up to see the video thumbnails and audio waveforms.
        // We need to substract dragbar and timeline to leave room.
        const int maxTileHeight = tileH - kMinEditModeH;

        // Force a resize of the timeline to refresh its sizes calling
        // timelineui::TimelineWidget's _sizeHintEvent recursively.
        H = ui->uiTimeline->getGeometry().h();
        H /= pixels_unit;
        if (H >= maxTileHeight)
            H = maxTileHeight;
        ui->uiTimeline->size(W, H);

        H = ui->uiTimeline->getGeometry().h() + 16; // + 16 is needed
        H /= pixels_unit;
        ui->uiTimeline->size(W, H);

        if (H >= maxTileHeight)
            H = maxTileHeight;
        return H;
    }

    void set_edit_button(EditMode mode, ViewerUI* ui)
    {
        Fl_Button* b = ui->uiEdit;

        bool active = (mode == EditMode::kFull || mode == EditMode::kSaved);

        if (active)
        {
            // The returned size is not needed here, but calculating it also
            // resizes the timeline widget.
            calculate_edit_viewport_size(ui);
            const int H = ui->uiTimelineGroup->h();
            if (H <= kMinEditModeH || !ui->uiTimelineGroup->visible())
                active = false;
        }

        b->value(active);
        b->labelcolor(active ? fl_rgb_color(255, 255, 255) : FL_FOREGROUND_COLOR);
        b->redraw();

        if (active && ui->uiTimeline->isEditable())
        {
            ui->uiEditGroup->show();
            ui->uiActionGroup->hide();
        }
        else
        {
            ui->uiEditGroup->hide();
            ui->uiActionGroup->show();
        }
    }

    void set_edit_mode_cb(EditMode mode, ViewerUI* ui)
    {
        // Store previous editmode
        previousEditMode =
            (editMode == EditMode::kNone) ? EditMode::kTimeline : editMode;

        // This is the main tile position.
        const int tileGroupY = ui->uiTileGroup->y();
        const int tileGroupH = ui->uiTileGroup->h();

        // This is the timeline group within the tile.
        const int oldY = ui->uiTimelineGroup->y();
        int newY = oldY;

        // Set some defaults
        int H = kMinEditModeH;           // min. timeline height
        int viewGroupH = tileGroupH - H; // max. viewport with timeline

        auto player = ui->uiView->getTimelinePlayer();
        if (mode == EditMode::kFull && player)
        {
            // If full editing, save the edit mode
            H = calculate_edit_viewport_size(ui);
            viewGroupH = tileGroupH - H;
            newY = tileGroupY + viewGroupH;
            editMode = mode;
            editModeH = H;
            ui->uiBottomBar->show();
        }
        else if (mode == EditMode::kSaved)
        {
            H = editModeH;
            viewGroupH = tileGroupH - H;
            newY = tileGroupY + viewGroupH;
            editMode = mode;
            ui->uiBottomBar->show();
        }
        else if (mode == EditMode::kNone)
        {
            // \@note:  When going to presentation mode, we set the timeline
            //          mode to None.  We calculate the viewGroupH (height),
            //          but we must not calculate H as 0, as that would collapse
            //          the timeline and can crash the X11 server.
            viewGroupH = tileGroupH;
            H = kMinEditModeH; // timeline height
            newY = oldY;
            editMode = mode;
            ui->uiBottomBar->hide();
        }
        else
        {
            // Timeline mode
            H = kMinEditModeH; // timeline height
            viewGroupH = tileGroupH - H;
            newY = tileGroupY + viewGroupH;
            editMode = mode;
            ui->uiBottomBar->show();
        }

        updateTimelineVisibility(ui);

        applyEditLayout(ui, viewGroupH, newY, H);

        // Change the edit button status
        set_edit_button(editMode, ui);

        // EditMode::kNone is used when we go to presentation mode.
#ifdef MRV2_NETWORK
        if (mode != EditMode::kNone)
        {
            Message msg;
            msg["command"] = "Editing";
            msg["value"] = mode;
            msg["height"] = H / ui->uiView->pixels_per_unit();
            tcp->pushMessage(msg);
        }
#endif

        const bool active =
            (editMode == EditMode::kFull || editMode == EditMode::kSaved);
        if (active && !feature_needs_edit_or_later())
        {
            ui->uiEditGroup->hide();
            ui->uiActionGroup->show();
        }
    }

    // New: explicit base directory, used by remote-download expansion.
    const std::vector<file::Path> getOtioTimelinePaths(
        const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&
            otioTimeline,
        const std::string& directory)
    {
        std::vector<file::Path> out;
        file::PathOptions options;
        forEachClip(
            otioTimeline.value->tracks(), true,
            [&](Track* track, Clip* clip)
            {
                auto media = clip->media_reference();
                const bool isAudio = track->kind() == Track::Kind::audio;

                // Audio tracks only use external references.
                if (dynamic_cast<OTIO_NS::ExternalReference*>(media) ||
                    (!isAudio &&
                     dynamic_cast<OTIO_NS::ImageSequenceReference*>(media)))
                {
                    out.push_back(timeline::getPath(media, directory, options));
                }
            });
        return out;
    }

    // Old call sites (opening a local .otio) keep working unchanged:
    const std::vector<file::Path> getOtioTimelinePaths(
        const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&
            otioTimeline)
    {
        return getOtioTimelinePaths(otioTimeline, currentDirectory() + '/');
    }

} // namespace mrv
