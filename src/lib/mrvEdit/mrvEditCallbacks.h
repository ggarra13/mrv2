// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include <vector>
#include <string>
#include <filesystem>
namespace fs = std::filesystem;

#include <tlTimeline/Edit.h>
#include <tlTimeline/Util.h>

#include "mrvEdit/mrvEditMode.h"

class Fl_Menu_;
class ViewerUI;

namespace mrv
{
    using namespace tl;

    class TimelinePlayer;
    using OTIO_NS::Timeline;

    //@{
    //! Store timeline in undo queue.
    void edit_store_undo(TimelinePlayer*, ViewerUI* ui);
    void edit_clear_redo(ViewerUI* ui);
    //@}

    //! Return whether edit has undo.
    bool edit_has_undo();

    //! Return whether edit has redo.
    bool edit_has_redo();

    //! Changes selections on the timeline.  Only used in network connections.
    void edit_timeline_select(const std::vector<tl::timeline::MoveData>& moves,
                              ViewerUI* ui);

    //! Handle move of clip (used in shifting clips around in tlRender).
    //! Handles also trims and rolls.
    void edit_move_clip_annotations(
        const std::vector<tl::timeline::MoveData>& moves, ViewerUI* ui);

    //! Set the temporary EDL for a drag item callback.
    void toOtioFile(TimelinePlayer*, ViewerUI* ui);

    //! Make path relative to another fileName if possible.
    file::Path
    getRelativePath(const file::Path& path, const fs::path& fileName);

    //! Make paths of an OTIO_NS::Timeline absolute.
    void makePathsAbsolute(TimelinePlayer* player, ViewerUI* ui);

    //! Menu function to copy one frame to the buffer.
    void edit_frame_copy_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to cut one frame from the timeline.
    void edit_frame_cut_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to paste one frame from the buffer.
    void edit_frame_paste_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to insert one frame from the buffer.
    void edit_frame_insert_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to slice the timeline.
    void edit_time_slice_clip_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to remove item(s) from the timeline.
    void edit_time_remove_clip_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to insert an audio clip at current time.
    void edit_time_insert_audio_clip(ViewerUI* ui, const std::string& audioFile);

    //! Edit callbacks that open audio file requesters.
    void edit_time_insert_audio_clip_cb(Fl_Menu_* w, ViewerUI* ui);

    //! Menu function to insert an audio gap at current time.
    void edit_time_insert_audio_gap_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to remove audio clip(s) at current time.
    void edit_time_remove_audio_clip_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to remove audio gap at current time.
    void edit_time_remove_audio_gap_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to insert an audio gap at current time.
    void edit_time_insert_video_gap_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to remove audio gap at current time.
    void edit_time_remove_video_gap_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to add a video track above.
    void edit_add_video_track_above_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to add an audio track.
    void edit_add_audio_track_above_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to add a video track above.
    void edit_add_video_track_below_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to add an audio track.
    void edit_add_audio_track_below_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to remove selected items.
    void edit_selected_remove_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to add a transition between 2 or 4 selected items.
    void edit_selected_add_transition_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to undo an edit or annotation.
    void edit_undo_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Menu function to redo an edit or annotation.
    void edit_redo_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Edit function to shift annotations in a timeRange to a start time
    void shiftAnnotations(
        const OTIO_NS::TimeRange& range, const OTIO_NS::RationalTime& startTime,
        ViewerUI* ui);

    //! Refresh file cache
    void refresh_file_cache_cb(Fl_Menu_* m, void* d);

    //! Create new timeline from selected clip.
    void create_new_timeline_cb(ViewerUI* ui);

    //! Add clip to otio timeline.
    void add_clip_to_new_timeline_cb(const int, ViewerUI* ui);

    //! Add clip to otio timeline.
    void add_clip_to_timeline_cb(const int, ViewerUI* ui);

    //! Save current OTIO timeline (EDL) to a permanent place on disk.
    void save_timeline_to_disk_cb(Fl_Menu_* m, ViewerUI* ui);

    //! Save current OTIO timeline (EDL) to a filename.
    void save_timeline_to_disk(const std::string& otioFile);

    //! Replace current clip in otio timeline with newClipPath.
    bool replaceClipPath(tl::file::Path newClipPath, ViewerUI* ui);

    //! Get Active Tracks.
    bool getActiveTracks(
        std::vector<std::string>& tracks, std::vector<bool>& tracksActive,
        ViewerUI* ui);

    //! Toggle Track Enabled (active) state.
    bool toggleTrack(unsigned trackIndex, ViewerUI* ui);

    //
    // Set the edit mode height.
    //
    extern EditMode editMode;  // current edit mode
    extern EditMode previousEditMode;
    extern int editModeH;

    void save_edit_mode_state(ViewerUI* ui);
    void set_edit_button(EditMode mode, ViewerUI* ui);
    void set_edit_mode_cb(EditMode mode, ViewerUI* ui);

    //! Calculate the size of the edit viewport based on
    //! loaded timelines.
    int  calculate_edit_viewport_size(ViewerUI* ui);

    //! Resize the edit viewport to fit.
    void resize_edit_viewport_to_fit(ViewerUI* ui);

    const std::vector<file::Path> getOtioTimelinePaths(
        const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>& otioTimeline,
        const std::string& directory);
} // namespace mrv
