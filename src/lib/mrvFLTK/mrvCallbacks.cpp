// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include "mrvWidgets/mrvHUDUI.h"
#include "mrvWidgets/mrvOCIOPresetsUI.h"
#include "mrvWidgets/mrvHotkeyUI.h"
#include "mrvWidgets/mrViewer.h"
#include "mrvWidgets/make_ocio_chooser.h"
#include "mrvWidgets/mrvSaveImageOptionsUI.h"
#if !defined(__EMSCRIPTEN__) && defined(TLRENDER_FFMPEG)
#    include "mrvWidgets/mrvSaveMovieOptionsUI.h"
#    include "mrvWidgets/mrvURLMovieUI.h"
#endif

#include "mrvApp/mrvSettingsObject.h"
#include "mrvApp/mrvApp.h"

#ifdef OPENGL_BACKEND
#include "mrvGL/mrvGLShape.h"
#include "mrvGL/mrvGLTextEdit.h"
#endif

#ifdef VULKAN_BACKEND
#include "mrvVk/mrvVkShape.h"
#include "mrvVk/mrvVkTextEdit.h"
#endif

#ifdef WEBGPU_BACKEND
#include "mrvWGPU/mrvWGPUShape.h"
#include "mrvWGPU/mrvWGPUTextEdit.h"
#endif

#include "mrvUI/mrvAsk.h"
#include "mrvUI/mrvDesktop.h"
#include "mrvUI/mrvMenus.h"

#include "mrvNetwork/mrvTCP.h"
#include "mrvNetwork/mrvCypher.h"
#include "mrvNetwork/mrvFilesModelItem.h"

#include "mrvPanels/mrvPanelsCallbacks.h"

#include "mrvFl/mrvVersioning.h"
#include "mrvFl/mrvOCIO.h"
#include "mrvFl/mrvSession.h"
#include "mrvFl/mrvStereo3DAux.h"

#include "mrvFLTK/mrvCallbacks.h"
#include "mrvFLTK/mrvFileRequester.h"
#include "mrvFLTK/mrvSave.h"

#include "mrvEdit/mrvEditUtil.h"

#ifdef MRV2_PDF
#    include "mrvPDF/mrvSavePDF.h"
#endif


#include "mrvFlmm/Flmm_ColorA_Chooser.h"

#include "mrvWidgets/mrvMultilineInput.h"
#include "mrvWidgets/mrvPanelGroup.h"
#include "mrvWidgets/mrvSecondaryWindow.h"

#include "mrvOptions/mrvSaveOptions.h"

#include "mrvFl/mrvIO.h"



#include "mrvCore/mrvHome.h"
#ifndef __EMSCRIPTEN__
#    include "mrvCore/mrvLicensing.h"
#endif
#include "mrvCore/mrvUtil.h"

#include "mrvOS/mrvOS.h"
#include "mrvOS/mrvFileManager.h"

#include <tlTimelineUI/IItem.h>

#include <tlIO/System.h>

#include <tlCore/StringFormat.h>

#include <FL/Fl.H>
#include <FL/filename.H> // for fl_open_uri()

#ifdef _WIN32
#include <winsock2.h>
#endif

#include <iostream>
#include <fstream>
#include <iomanip>

namespace
{
    const char* kModule = "cback";
}

namespace mrv
{
    namespace
    {
        /**
         * Save session implementation.
         *
         * @param file fileName to save the session as
         * @param ui   ViewerUI* handle
         *
         * @return 0 for false, 1 for success.
         */
        int save_session_impl(const std::string& file, ViewerUI* ui)
        {
            auto model = ui->app->filesModel();
            auto files = model->observeFiles()->get();

            bool hasEDLs = false;
            for (const auto& file : files)
            {
                if (file::isTemporaryEDL(file->path))
                {
                    hasEDLs = true;
                    break;
                }
            }

            if (hasEDLs)
            {
                int ok = fl_choice(
                    _("You have EDLs in the current session.  These "
                      "will not be saved in the session file.  "
                      "Do you want to continue?"),
                    _("No"), _("Yes"), NULL, NULL);
                if (!ok)
                    return 0;
            }

            if (session::save(file))
            {
                auto settings = ui->app->settings();
                settings->addRecentFile(file);
            }

            ui->uiMain->update_title_bar();
            return 1;
        }
    }

    /**
     * Check for unsaved edits or unsaved annotations and ask the user
     * if he wants to save the session.
     *
     * @param ui ViewerUI* handle
     *
     * @return 0 for Cancel, 1 for Save, 2 for Don't Save.
     */
    int check_for_changes(ViewerUI* ui)
    {
        if (mrv::App::unsaved_edits || mrv::App::unsaved_annotations)
        {

            int choice = fl_choice(
                _("You have unsaved changes. "
                  "Do you want to save the session before closing?"),
                _("Cancel"), _("Save"), _("Don't Save"), nullptr);
            if (choice == 1)
            {
                const std::string& file = save_session_file();
                if (file.empty())
                    return 0;

                if (save_session_impl(file, ui))
                {
                    session::setCurrent(file);
                }
                else
                {
                    return 0;
                }
            }
            return choice;
        }
        return 1;
    }

    using namespace panel;

    WindowCallback kWindowCallbacks[] = {
        {_("Annotations"), (Fl_Callback*)annotations_panel_cb},
        {_("Background"), (Fl_Callback*)background_panel_cb},
        {_("Color"), (Fl_Callback*)color_panel_cb},
        {_("Color Area"), (Fl_Callback*)color_area_panel_cb},
        {_("Compare"), (Fl_Callback*)compare_panel_cb},
        {_("Environment Map"), (Fl_Callback*)environment_map_panel_cb},
        {_("Files"), (Fl_Callback*)files_panel_cb},
        {_("Histogram"), (Fl_Callback*)histogram_panel_cb},
        {_("Logs"), (Fl_Callback*)logs_panel_cb},
        {_("Media Information"), (Fl_Callback*)image_info_panel_cb},
#ifdef TLRENDER_NDI
        {_("NDI"), (Fl_Callback*)ndi_panel_cb},
#endif
        {_("Notes"), (Fl_Callback*)notes_panel_cb},
#ifdef MRV2_PYBIND11
        {_("Python"), (Fl_Callback*)python_panel_cb},
#endif
        {_("Settings"), (Fl_Callback*)settings_panel_cb},
        {_("Stereo 3D"), (Fl_Callback*)stereo3D_panel_cb},
#ifdef TLRENDER_USD
        {_("USD"), (Fl_Callback*)usd_panel_cb},
#endif
        {_("Vectorscope"), (Fl_Callback*)vectorscope_panel_cb},
        {_("Waveform"), (Fl_Callback*)waveform_panel_cb},
#ifdef MRV2_NETWORK
        {_("WebRTC"), (Fl_Callback*)webrtc_panel_cb},
#endif
        {_("Statistics"), (Fl_Callback*)stats_panel_cb},
        {_("Hotkeys"), (Fl_Callback*)nullptr},
        {_("Preferences"), (Fl_Callback*)nullptr},
        {_("About"), (Fl_Callback*)nullptr},
        {nullptr, nullptr}};

    namespace
    {
        void reset_timeline(ViewerUI* ui)
        {
            if (panel::imageInfoPanel)
                panel::imageInfoPanel->setTimelinePlayer(nullptr);
            ui->uiTimeline->setTimelinePlayer(nullptr);
            ui->uiTimeline->redraw();
            OTIO_NS::RationalTime start = OTIO_NS::RationalTime(1, 24);
            OTIO_NS::RationalTime end = OTIO_NS::RationalTime(50, 24);

#ifdef __EMSCRIPTEN__
            auto c = ui;
#else
            TimelineClass* c = ui->uiTimeWindow;
#endif
            c->uiFrame->setTime(start);
            c->uiStartFrame->setTime(start);
            c->uiEndFrame->setTime(end);

            // if (panel::annotationsPanel)
            // {
            //     panel::annotationsPanel->notes->value("");
            // }
        }

    } // namespace

    void open_files_cb(const std::vector< std::string >& files, ViewerUI* ui)
    {
        ui->app->open(files);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void
    open_single_files_cb(const std::vector< std::string >& files, ViewerUI* ui)
    {
        auto settings = ui->app->settings();
        int savedDigits = settings->getValue<int>("Misc/MaxFileSequenceDigits");
        settings->setValue("Misc/MaxFileSequenceDigits", 0);

        for (const auto& file : files)
        {
            ui->app->open(file);
        }

        settings->setValue("Misc/MaxFileSequenceDigits", savedDigits);

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void open_file_cb(const std::string& file, ViewerUI* ui)
    {
        ui->app->open(file);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void open_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Open a movie or a sequence."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const std::vector<std::string>& files = open_image_file(NULL, true);
        open_files_cb(files, ui);
    }

    void open_url_movie_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Open a movie stored on the web with "
                                          "https protocol.  Demo movie is "
                                          "default."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#if !defined(__EMSCRIPTEN__) && defined(TLRENDER_FFMPEG)
        URLMovieUI urlMovie;
        while (urlMovie.uiMain->shown())
        {
            Fl::check();
        }
        if (urlMovie.cancel)
            return;

        std::string url = urlMovie.uiURL->value();
        std::string user = urlMovie.uiUser->value();
        std::string password = urlMovie.uiPassword->value();
        std::string suffix = urlMovie.uiSuffix->value();

        if (url.substr(0, 8) != "https://" &&
            url.substr(0, 7) != "http://")
        {
            url = "https://" + url;
        }

        std::vector<std::string> files;
        std::string full_url = url;
        if (!user.empty())
            full_url += "?user=" + user;
        if (!password.empty())
            full_url += ";password=" + password;
        if (!suffix.empty())
            full_url += suffix;

        files.push_back(full_url);

        open_files_cb(files, ui);
#endif
    }

    void open_single_image_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Open a single image even if it "
                                          "is part of a sequence."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const std::vector<std::string>& files = open_image_file(NULL, false);
        open_single_files_cb(files, ui);
    }

    void open_recent_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Load the selected file."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(w->mvalue());
        if (!item || !item->label())
            return;
        std::vector<std::string> files;
        std::string file = item->label();
        files.push_back(file);
        open_files_cb(files, ui);
    }

    void open_separate_audio_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Open a sequence with an audio "
                                          "file."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->app->openSeparateAudioDialog();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void open_directory_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Open all files in a directory."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        std::string dir = open_directory(NULL);
        if (dir.empty())
            return;

        if (!file::isDirectory(dir))
            return;

        std::vector<std::string> movies, sequences, audios;
        parse_directory(dir, movies, sequences, audios);

        for (const auto& movie : movies)
        {
            ui->app->open(movie);
        }
        for (const auto& sequence : sequences)
        {
            ui->app->open(sequence);
        }
        for (const auto& audio : audios)
        {
            ui->app->open(audio);
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void open_new_instance_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Open a new instance of the player."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifndef __EMSCRIPTEN__
#ifdef _WIN32
        std::string program = rootpath() + "/bin/mrv2.exe";
#else
        std::string program = rootpath() + "/bin/mrv2.sh";
#endif
        int ret = os::exec_command_no_block(program.c_str());
        if (ret != 0)
        {
            LOG_ERROR(_("Could not open a new mrv2 instance"));
        }
#endif
    }

    void previous_file_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Previous File, Looping to End."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = ui->app->filesModel();
        model->prev();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void next_file_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Next File, Looping to Start."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = ui->app->filesModel();
        model->next();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void previous_file_limited_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Previous File."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = ui->app->filesModel();
        auto Aindex = model->observeAIndex()->get();
        if (Aindex <= 0)
            return;
        model->prev();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void next_file_limited_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Next File."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = ui->app->filesModel();
        auto numFiles = model->observeFiles()->getSize();
        auto Aindex = model->observeAIndex()->get();
        if (Aindex + 1 >= numFiles)
            return;
        model->next();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void goto_file_cb(Fl_Widget* w, void* data)
    {
        ViewerUI* ui = App::ui;
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Listed File."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        size_t Aindex = (size_t)data;
        auto model = App::app->filesModel();
        auto numFiles = model->observeFiles()->getSize();
        if (Aindex < 0 || Aindex >= numFiles)
            return;
        model->setA(Aindex);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void select_Bfile_cb(Fl_Widget* w, void* data)
    {
        ViewerUI* ui = App::ui;
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Select B File."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        size_t Bindex = (size_t)data;
        auto model = App::app->filesModel();
        auto numFiles = model->observeFiles()->getSize();
        if (Bindex < 0 || Bindex >= numFiles)
            return;

        const auto bIndexes = model->observeBIndexes()->get();
        const auto i = std::find(bIndexes.begin(), bIndexes.end(), Bindex);
        model->setB(Bindex, i == bIndexes.end());
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_compare_timelines_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Timelines Comparison in Edit Viewport when Comparing clips."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }

        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        bool value = item->value();
        ui->uiTimeline->setCompareTimelines(value);
        ui->uiTimeline->redraw();
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_compare_a_and_b_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle A and B comparison."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto aIndex = model->observeAIndex()->get();
        if (aIndex < 0)
            return;
        auto bIndexes = model->observeBIndexes()->get();
        if (bIndexes.size() != 1)
            return;

        model->setA(bIndexes[0]);
        model->setB(aIndex, true);

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_a_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare A."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::A;
        model->setCompareOptions(o);

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_b_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare B."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::B;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_wipe_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare Wipe."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Wipe;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_overlay_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare Overlay."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Overlay;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_difference_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare A - B difference."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Difference;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_add_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare A + B."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Add;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_multiply_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare A * B."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Multiply;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_butterfly_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare A next to flipped B."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Butterfly;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_horizontal_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare A and B Horizontally."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Horizontal;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_vertical_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare A and B Vertically."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Vertical;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void compare_tile_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Compare A and one or many clips Tiled."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto model = App::app->filesModel();
        auto o = model->observeCompareOptions()->get();
        o.mode = timeline::CompareMode::Tile;
        model->setCompareOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    static std::string lastSavedFile;
    static mrv::SaveOptions lastSavedOptions;

    void save_single_frame_renaming(Fl_Menu_* w, ViewerUI* ui, bool rename)
    {
#ifndef __EMSCRIPTEN__
        auto model = ui->app->filesModel();
        auto Afile = model->observeA()->get();
        if (!Afile)
            return;

        const std::string& file = save_single_image(Afile->path.get().c_str());
        if (file.empty())
            return;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        std::string extension = tl::file::Path(file).getExtension();
        extension = string::toLower(extension);
        if (extension.empty())
        {
            LOG_ERROR(_("File extension cannot be empty."));
            return;
        }

        bool valid_for_exr = false;
        if (extension == ".exr")
        {
            valid_for_exr = true;
        }

        SaveImageOptionsUI saveOptions(extension, valid_for_exr);
        if (saveOptions.cancel)
            return;

        mrv::SaveOptions options;
        int value;

        options.annotations =
            static_cast<bool>(saveOptions.Annotations->value());
        options.resolution =
            static_cast<SaveResolution>(saveOptions.Resolution->value());
        value = saveOptions.ExportMode->value();
        options.exportMode = static_cast<tl::timeline::HDRExportMode>(value);


#ifdef TLRENDER_EXR
        value = saveOptions.PixelType->value();
        if (value == 0)
            options.exrPixelType = tl::image::PixelType::RGBA_F16;
        else if (value == 1)
            options.exrPixelType = tl::image::PixelType::RGBA_F32;
        value = saveOptions.Compression->value();
        options.exrCompression = static_cast<Imf::Compression>(value);
        value = saveOptions.Contents->value();
        options.exrSaveContents = static_cast<mrv::SaveContents>(value);
        options.zipCompressionLevel =
            static_cast<int>(saveOptions.ZipCompressionLevel->value());
        options.dwaCompressionLevel = saveOptions.DWACompressionLevel->value();
        options.zstdCompressionLevel = saveOptions.zstdCompressionLevel->value();
        options.lj2kCompressionLevel = saveOptions.lj2kCompressionLevel->value();
#endif

        options.noRename = !rename;

        if (save_single_frame(file, ui, options) == 0)
        {
            lastSavedFile = file;
            lastSavedOptions = options;
            lastSavedOptions.noRename = true;
        }
#endif
    }

    void save_single_frame_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Save a single frame of the current "
                                          "clip."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifndef __EMSCRIPTEN__
        save_single_frame_renaming(w, ui, true);
#endif
    }

    void save_single_frame_to_folder_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Keep saving frames to the same "
                                          "folder."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        if (lastSavedFile.empty())
            return save_single_frame_renaming(w, ui, false);

        file::Path path(lastSavedFile);
        auto currentTime = player->currentTime();
        std::string file = path.getFrame(currentTime.value());

#ifndef __EMSCRIPTEN__
        save_single_frame(file, ui, lastSavedOptions);
#endif
    }

    void save_audio_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Save the audio of the current "
                                          "clip."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#if !defined(__EMSCRIPTEN__) && defined(TLRENDER_FFMPEG)

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const auto& ioInfo = player->ioInfo();
        if (!ioInfo.audio.isValid())
            return;

        std::string file = save_audio_file();
        if (file.empty())
            return;

        std::string extension = tl::file::Path(file).getExtension();
        extension = string::toLower(extension);
        if (!file::isAudio(extension))
        {
            LOG_ERROR(_("Saving audio but not with an audio extension."));
            return;
        }

        mrv::SaveOptions options;
        bool hasAudio = true;
        bool hasVideo = false;
        bool audioOnly = true;

        SaveMovieOptionsUI saveOptions(hasAudio, audioOnly);
        if (saveOptions.cancel)
            return;

        options.video = options.saveVideo = false;
        int value = saveOptions.AudioCodec->value();
        options.ffmpegAudioCodec = static_cast<tl::ffmpeg::AudioCodec>(value);

        try
        {
            save_movie_or_sequence(file, ui, options);
        }
        catch (const std::exception& e)
        {
            LOG_ERROR(e.what());
        }
#endif  // !__EMSCRIPTEN__
    }

    void save_movie_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Export a movie or a sequence."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }

#ifndef __EMSCRIPTEN__
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const auto& ioInfo = player->ioInfo();
        bool audioOnly = ioInfo.video.empty();

        std::string file;
        if (audioOnly)
            file = save_audio_file();
        else
            file = save_movie_or_sequence_file();
        if (file.empty())
            return;

        std::string extension = tl::file::Path(file).getExtension();
        extension = string::toLower(extension);
        if (extension.empty())
        {
            LOG_ERROR(_("File extension cannot be empty."));
            return;
        }

        if (extension == ".otio")
        {
            save_timeline_to_disk(file);
            return;
        }

        mrv::SaveOptions options;
        bool annotations_frames_only = false;

#ifdef TLRENDER_FFMPEG
        if (file::isMovie(extension) || file::isAudio(extension))
        {
            bool hasAudio = false;
            if (ioInfo.audio.isValid())
                hasAudio = true;

            bool hasVideo = !ioInfo.video.empty();

            if (!hasAudio && file::isAudio(extension))
            {
                LOG_ERROR(
                    _("Saving audio but current clip does not have audio."));
                return;
            }

            if (hasVideo && file::isAudio(extension))
            {
                LOG_ERROR(_("Saving video but with an audio extension."));
                return;
            }

            SaveMovieOptionsUI saveOptions(hasAudio, audioOnly);
            if (saveOptions.cancel)
                return;

            options.annotations =
                static_cast<bool>(saveOptions.Annotations->value());
            options.resolution =
                static_cast<SaveResolution>(saveOptions.Resolution->value());

            int value;
            value = saveOptions.Profile->value();

            const Fl_Menu_Item* item = &saveOptions.Profile->menu()[value];

            // We need to iterate through all the profiles, as some profiles
            // may be hidden from the UI due to FFmpeg being compiled as
            // LGPL.
            int index = 0;
            auto entries = tl::ffmpeg::getProfileLabels();
            for (auto entry : entries)
            {
                if (entry == item->label())
                {
                    options.ffmpegProfile =
                        static_cast<tl::ffmpeg::Profile>(index);
                }
                ++index;
            }

            std::string preset;
            value = saveOptions.Preset->value();
            if (value >= 0)
            {
                const Fl_Menu_Item* item = &saveOptions.Preset->menu()[value];
                if (item->label())
                {
                    auto entries = tl::ffmpeg::getProfileLabels();
                    std::string profileName =
                        entries[(int)options.ffmpegProfile];
                    preset = tl::string::toLower(profileName) + "-" +
                             item->label() + ".pst";
                    options.ffmpegPreset = presetspath() + preset;
                    if (!file::isReadable(options.ffmpegPreset))
                    {
                        options.ffmpegPreset = "";
                    }
                }
            }

            std::string pixelFormat;
            value = saveOptions.PixelFormat->value();
            if (value >= 0)
            {
                const Fl_Menu_Item* item =
                    &saveOptions.PixelFormat->menu()[value];
                if (item->label())
                {
                    options.ffmpegPixelFormat = item->label();
                }
            }
            value = saveOptions.AudioCodec->value();
            options.ffmpegAudioCodec =
                static_cast<tl::ffmpeg::AudioCodec>(value);

            options.ffmpegHardwareEncode = saveOptions.Hardware->value();
            options.ffmpegOverride = saveOptions.Override->value();
            if (options.ffmpegOverride)
            {
                const Fl_Menu_Item* item;

                item = &saveOptions.ColorRange
                            ->menu()[saveOptions.ColorRange->value()];
                options.ffmpegColorRange = item->label();

                item = &saveOptions.ColorSpace
                            ->menu()[saveOptions.ColorSpace->value()];
                options.ffmpegColorSpace = item->label();

                item = &saveOptions.ColorPrimaries
                            ->menu()[saveOptions.ColorPrimaries->value()];
                options.ffmpegColorPrimaries = item->label();

                item = &saveOptions.ColorTRC
                            ->menu()[saveOptions.ColorTRC->value()];
                options.ffmpegColorTRC = item->label();
            }
        }
        else
#endif
        {
            bool valid_for_exr = false;
            if (extension == ".exr")
            {
                valid_for_exr = true;
            }

            SaveImageOptionsUI saveOptions(extension, valid_for_exr);
            if (saveOptions.cancel)
                return;

            options.annotations =
                static_cast<bool>(saveOptions.Annotations->value());
            options.resolution =
                static_cast<SaveResolution>(saveOptions.Resolution->value());
            annotations_frames_only =
                static_cast<bool>(saveOptions.AnnotationFramesOnly->value());

            int value;
            value = saveOptions.ExportMode->value();
            options.exportMode = static_cast<tl::timeline::HDRExportMode>(value);

#ifdef TLRENDER_EXR
            value = saveOptions.PixelType->value();
            if (value == 0)
                options.exrPixelType = tl::image::PixelType::RGBA_F16;
            if (value == 1)
                options.exrPixelType = tl::image::PixelType::RGBA_F32;

            value = saveOptions.Compression->value();
            options.exrCompression = static_cast<Imf::Compression>(value);

            options.zipCompressionLevel =
                static_cast<int>(saveOptions.ZipCompressionLevel->value());
            options.dwaCompressionLevel =
                saveOptions.DWACompressionLevel->value();
#endif
        }

        if (annotations_frames_only)
        {
            auto times = player->getAnnotationTimes();
            save_multiple_frames(file, times, ui, options);
        }
        else
        {
            try
            {
                save_movie_or_sequence(file, ui, options);
            }
            catch (const std::exception& e)
            {
                LOG_ERROR(e.what());
            }
        }
#endif
    }

    void save_pdf_cb(Fl_Menu_* w, ViewerUI* ui)
    {
#ifdef MRV2_PDF
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Save annotations as a PDF."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const auto& annotations = player->getAllAnnotations();
        if (annotations.empty())
            return;

        const std::string& file = save_pdf();
        if (file.empty())
            return;

        save_pdf(file, ui);
#endif
    }

    void save_annotations_only_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Save annotations only as a movie "
                                          "or sequence."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifndef __EMSCRIPTEN__
        auto view = ui->uiView;
        auto player = view->getTimelinePlayer();
        if (!player)
            return;

        const auto& ioInfo = player->ioInfo();

        const auto& annotations = player->getAllAnnotations();
        if (annotations.empty())
            return;

        const std::string& file = save_movie_or_sequence_file();
        if (file.empty())
            return;

        std::string extension = tl::file::Path(file).getExtension();
        extension = string::toLower(extension);
        if (extension.empty())
        {
            LOG_ERROR(_("File extension cannot be empty."));
            return;
        }

        if (extension == ".otio")
        {
            LOG_ERROR(_("Cannot save annotations to .otio file"));
            return;
        }

        mrv::SaveOptions options;
        bool annotations_frames_only = false;

#ifdef TLRENDER_FFMPEG
        if (file::isMovie(extension) || file::isAudio(extension))
        {
            bool hasAudio = false;
            if (ioInfo.audio.isValid())
                hasAudio = true;

            bool hasVideo = !ioInfo.video.empty();

            if (!hasAudio && file::isAudio(extension))
            {
                LOG_ERROR(
                    _("Saving audio but current clip does not have audio."));
                return;
            }

            if (hasVideo && file::isAudio(extension))
            {
                LOG_ERROR(_("Saving video but with an audio extension."));
                return;
            }

            SaveMovieOptionsUI saveOptions(hasAudio, false);
            if (saveOptions.cancel)
                return;

            options.annotations =
                static_cast<bool>(saveOptions.Annotations->value());
            options.resolution =
                static_cast<SaveResolution>(saveOptions.Resolution->value());

            int value;
            value = saveOptions.Profile->value();

            const Fl_Menu_Item* item = &saveOptions.Profile->menu()[value];

            // We need to iterate through all the profiles, as some profiles
            // may be hidden from the UI due to FFmpeg being compiled as
            // LGPL.
            int index = 0;
            auto entries = tl::ffmpeg::getProfileLabels();
            for (auto entry : entries)
            {
                if (entry == item->label())
                {
                    options.ffmpegProfile =
                        static_cast<tl::ffmpeg::Profile>(index);
                }
                ++index;
            }

            std::string preset;
            value = saveOptions.Preset->value();
            if (value >= 0)
            {
                const Fl_Menu_Item* item = &saveOptions.Preset->menu()[value];
                if (item->label())
                {
                    auto entries = tl::ffmpeg::getProfileLabels();
                    std::string profileName =
                        entries[(int)options.ffmpegProfile];
                    preset = tl::string::toLower(profileName) + "-" +
                             item->label() + ".pst";
                    options.ffmpegPreset = presetspath() + preset;
                    if (!file::isReadable(options.ffmpegPreset))
                    {
                        options.ffmpegPreset = "";
                    }
                }
            }

            std::string pixelFormat;
            value = saveOptions.PixelFormat->value();
            if (value >= 0)
            {
                const Fl_Menu_Item* item =
                    &saveOptions.PixelFormat->menu()[value];
                if (item->label())
                {
                    options.ffmpegPixelFormat = item->label();
                }
            }
            value = saveOptions.AudioCodec->value();
            options.ffmpegAudioCodec =
                static_cast<tl::ffmpeg::AudioCodec>(value);

            options.ffmpegHardwareEncode = saveOptions.Hardware->value();
            options.ffmpegOverride = saveOptions.Override->value();
            if (options.ffmpegOverride)
            {
                const Fl_Menu_Item* item;

                item = &saveOptions.ColorRange
                            ->menu()[saveOptions.ColorRange->value()];
                options.ffmpegColorRange = item->label();

                item = &saveOptions.ColorSpace
                            ->menu()[saveOptions.ColorSpace->value()];
                options.ffmpegColorSpace = item->label();

                item = &saveOptions.ColorPrimaries
                            ->menu()[saveOptions.ColorPrimaries->value()];
                options.ffmpegColorPrimaries = item->label();

                item = &saveOptions.ColorTRC
                            ->menu()[saveOptions.ColorTRC->value()];
                options.ffmpegColorTRC = item->label();
            }
        }
        else
#endif
        {
            bool valid_for_exr = false;
            if (extension == ".exr")
            {
                valid_for_exr = true;
            }

            SaveImageOptionsUI saveOptions(extension, valid_for_exr);
            if (saveOptions.cancel)
                return;

            options.annotations =
                static_cast<bool>(saveOptions.Annotations->value());
            annotations_frames_only =
                static_cast<bool>(saveOptions.AnnotationFramesOnly->value());

            int value;

#ifdef TLRENDER_EXR
            value = saveOptions.PixelType->value();
            if (value == 0)
                options.exrPixelType = tl::image::PixelType::RGBA_F16;
            if (value == 1)
                options.exrPixelType = tl::image::PixelType::RGBA_F32;

            value = saveOptions.Compression->value();
            options.exrCompression = static_cast<Imf::Compression>(value);

            options.zipCompressionLevel =
                static_cast<int>(saveOptions.ZipCompressionLevel->value());
            options.dwaCompressionLevel =
                saveOptions.DWACompressionLevel->value();
#endif
        }

        options.annotations = true;
        options.video = false;

        if (annotations_frames_only)
        {
            auto times = player->getAnnotationTimes();
            save_multiple_annotation_frames(file, times, ui, options);
        }
        else
        {
            try
            {
                save_movie_or_sequence(file, ui, options);
            }
            catch (const std::exception& e)
            {
                LOG_ERROR(e.what());
            }
        }
#endif
    }

    void save_annotations_as_json_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Save annotations as a .json file"));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifndef __EMSCRIPTEN__
        auto view = ui->uiView;
        auto player = view->getTimelinePlayer();
        if (!player)
            return;

        const auto& annotations = player->getAllAnnotations();
        if (annotations.empty())
            return;

        const std::string& file = save_annotations();
        if (file.empty())
            return;

        Message j;
        j["render_size"] = view->getRenderSize();

        std::vector< draw::Annotation > flatAnnotations;
        for (const auto& annotation : annotations)
        {
            flatAnnotations.push_back(*annotation.get());
        }
        j["annotations"] = flatAnnotations;

        std::ofstream f(file);
        f << j;
#endif
    }

    void close_current_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Close current file."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        int ok = check_for_changes(ui);
        if (ok == 0)
            return;

        App::unsaved_edits = false;
        App::unsaved_annotations = false;

#ifdef MRV2_NETWORK
        // Must come before model->close().
        if (ui->uiPrefs->SendMedia->value())
            tcp->pushMessage("closeCurrent", 0);
#endif

        auto model = ui->app->filesModel();
        model->close();

        ui->uiMain->update_title_bar();
        ui->uiMain->fill_menu(ui->uiMenuBar);

        auto images = model->observeFiles()->get();
        if (images.empty())
            reset_timeline(ui);
    }

    void close_all_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Close all files."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        int ok = check_for_changes(ui);
        if (ok == 0)
            return;

        App::unsaved_edits = false;
        App::unsaved_annotations = false;


        auto d = timeline::DisplayOptions();
        App::app->setDisplayOptions(d);

        ui->uiGain->value(1.F);
        ui->uiGain->do_callback();

        ui->uiGamma->value(1.F);
        ui->uiGamma->do_callback();

        ui->uiSaturation->value(1.F);
        ui->uiSaturation->do_callback();

        ui->uiView->updateDisplayOptions();


#ifdef MRV2_NETWORK
        if (ui->uiPrefs->SendMedia->value())
            tcp->pushMessage("closeAll", 0);
#endif

        auto model = ui->app->filesModel();
        model->closeAll();

        ui->uiMain->update_title_bar();
        ui->uiMain->fill_menu(ui->uiMenuBar);

        reset_timeline(ui);
    }

    void exit_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Exit the program.  Warns if "
                                          "edits or annotations have been "
                                          "made."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        int ok = check_for_changes(ui);
        if (ok == 0)
            return;

        App::unsaved_edits = false;
        App::unsaved_annotations = false;

#ifdef MRV2_NETWORK
        tcp->lock();
#endif

        // Close all files
        close_all_cb(w, ui);

        // Store window preferences
        if (panel::colorPanel)
            panel::colorPanel->save();
        if (panel::filesPanel)
            panel::filesPanel->save();
        if (panel::colorAreaPanel)
            panel::colorAreaPanel->save();
        if (panel::comparePanel)
            panel::comparePanel->save();
        if (panel::settingsPanel)
            panel::settingsPanel->save();
        if (panel::logsPanel)
            panel::logsPanel->save();
        if (panel::annotationsPanel)
            panel::annotationsPanel->save();
        if (panel::notesPanel)
            panel::notesPanel->save();
        if (panel::imageInfoPanel)
            panel::imageInfoPanel->save();
        if (panel::histogramPanel)
            panel::histogramPanel->save();
        if (panel::vectorscopePanel)
            panel::vectorscopePanel->save();
        if (panel::waveformPanel)
            panel::waveformPanel->save();
        if (panel::environmentMapPanel)
            panel::environmentMapPanel->save();
#ifdef MRV2_PYBIND11
        if (panel::pythonPanel)
            panel::pythonPanel->save();
#endif
#ifdef TLRENDER_NDI
        if (panel::ndiPanel)
            panel::ndiPanel->save();
#endif
#ifdef TLRENDER_USD
        if (panel::usdPanel)
            panel::usdPanel->save();
#endif
        if (panel::stereo3DPanel)
            panel::stereo3DPanel->save();

        if (panel::backgroundPanel)
            panel::backgroundPanel->save();

        if (ui->uiSecondary)
            ui->uiSecondary->save();

        // Save preferences
        Preferences::save();

        // Delete all windows which will close all threads.
        delete ui->uiSecondary;
        ui->uiSecondary = nullptr;
        delete ui->uiAbout;
        ui->uiAbout = nullptr;
        delete ui->uiHotkey;
        ui->uiHotkey = nullptr;

        // Hide all PanelGroup windows
        PanelGroup::hide_all();

        // Delete all panels with images or threads
        delete panel::stereo3DPanel;
        panel::stereo3DPanel = nullptr;
        delete panel::filesPanel;
        panel::filesPanel = nullptr;
        delete panel::comparePanel;
        panel::comparePanel = nullptr;
#ifdef TLRENDER_NDI
        delete panel::ndiPanel;
        panel::ndiPanel = nullptr;
#endif

        // Delete Color Chooser
        delete colorChooser;

#ifndef __EMSCRIPTEN__
        // Release the floating license if any.
        release_license();
#endif

        // Remove any temporary EDLs in tmppath
        if (ui->uiPrefs->RemoveEDLs->value())
            removeTemporaryEDLs(ui);

        // Remove thumbnail system.
#ifdef VULKAN_BACKEND
        auto context = App::app->getContext();
        auto system  = context->getSystem<timelineui::ThumbnailSystem>();
        context->removeSystem(system);
        system.reset();
#endif

        Fl::hide_all_windows();

#ifdef MRV2_NETWORK
        tcp->unlock();
#endif

    }

    void previous_channel_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Previous layer."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        int value = ui->uiColorChannel->value();
        const int size = ui->uiColorChannel->size() - 1;
        --value;
        if (value < 0)
            value = size - 1;
        ui->uiColorChannel->value(value);
        ui->uiColorChannel->do_callback();
    }

    void next_channel_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Next layer."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        int value = App::ui->uiColorChannel->value();
        const int size = ui->uiColorChannel->size() - 1;
        ++value;
        if (value >= size)
            value = 0;
        ui->uiColorChannel->value(value);
        ui->uiColorChannel->do_callback();
    }

#ifdef VULKAN_BACKEND
    void debanding_none_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("No debanding."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::ShaderOptions o = ui->uiView->getShaderOptions();
        o.debanding = timeline::Debanding::kNone;
        ui->uiView->setShaderOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void debanding_low_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Blur movie a bit to avoid "
                                          "banding."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::ShaderOptions o = ui->uiView->getShaderOptions();
        o.debanding = timeline::Debanding::Low;
        ui->uiView->setShaderOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void debanding_medium_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Blur movie medium to avoid "
                                          "banding."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::ShaderOptions o = ui->uiView->getShaderOptions();
        o.debanding = timeline::Debanding::Medium;
        ui->uiView->setShaderOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void debanding_high_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Blur movie high to avoid "
                                          "banding."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::ShaderOptions o = ui->uiView->getShaderOptions();
        o.debanding = timeline::Debanding::High;
        ui->uiView->setShaderOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }
#endif

    void minify_nearest_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Minify filter with nearest "
                                          "algorithm."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        // Legacy code
        {
            timeline::DisplayOptions o = ui->app->displayOptions();
            o.imageFilters.minify = timeline::ImageFilter::Nearest;
            ui->app->setDisplayOptions(o);
        }

        // New code
        {
            timeline::ImageOptions o = ui->app->imageOptions();
            o.imageFilters.minify = timeline::ImageFilter::Nearest;
            ui->app->setImageOptions(o);
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->redrawWindows();
    }

    void minify_linear_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Minify filter with linear "
                                          "algorithm."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        // Legacy code
        {
            timeline::DisplayOptions o = ui->app->displayOptions();
            o.imageFilters.minify = timeline::ImageFilter::Linear;
            ui->app->setDisplayOptions(o);
        }

        // New code
        {
            timeline::ImageOptions o = ui->app->imageOptions();
            o.imageFilters.minify = timeline::ImageFilter::Nearest;
            ui->app->setImageOptions(o);
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->redrawWindows();
    }

    void magnify_nearest_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Magnify filter with nearest "
                                          "algorithm."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        // Legacy code
        {
            timeline::DisplayOptions o = ui->app->displayOptions();
            o.imageFilters.magnify = timeline::ImageFilter::Nearest;
            ui->app->setDisplayOptions(o);
        }

        // New code
        {
            timeline::ImageOptions o = ui->app->imageOptions();
            o.imageFilters.magnify = timeline::ImageFilter::Linear;
            ui->app->setImageOptions(o);
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->redrawWindows();
    }

    void magnify_linear_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Magnify filter with linear "
                                          "algorithm."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        // Legacy code
        {
            timeline::DisplayOptions o = ui->app->displayOptions();
            o.imageFilters.magnify = timeline::ImageFilter::Linear;
            ui->app->setDisplayOptions(o);
        }

        // New code
        {
            timeline::ImageOptions o = ui->app->imageOptions();
            o.imageFilters.magnify = timeline::ImageFilter::Linear;
            ui->app->setImageOptions(o);
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->redrawWindows();
    }

    void mirror_x_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Mirror clip in X."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::DisplayOptions o = ui->app->displayOptions();
        o.mirror.x ^= 1;
        ui->app->setDisplayOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->updateCoords();
        ui->uiView->redrawWindows();
    }

    void mirror_y_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Mirror clip in Y."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::DisplayOptions o = ui->app->displayOptions();
        o.mirror.y ^= 1;
        ui->app->setDisplayOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->updateCoords();
        ui->uiView->redrawWindows();
    }

    void hdr_data_from_file_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Use HDR data from file."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::DisplayOptions o = ui->app->displayOptions();
        o.hdrInfo = timeline::HDRInformation::FromFile;
        ui->app->setDisplayOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->redrawWindows();
    }

    void hdr_data_inactive_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Don't use HDR data."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::DisplayOptions o = ui->app->displayOptions();
        o.hdrInfo = timeline::HDRInformation::Inactive;
        ui->app->setDisplayOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->redrawWindows();
    }

    void hdr_data_active_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Use Latest HDR data."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::DisplayOptions o = ui->app->displayOptions();
        o.hdrInfo = timeline::HDRInformation::Active;
        ui->app->setDisplayOptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
        ui->uiView->redrawWindows();
    }

    void rotate_plus_90_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Rotate image 90 degrees."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        float r = ui->uiView->getRotation();
        r += 90.F;
        if (r == 270.F)
            r = -90.F;
        ui->uiView->setRotation(r);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void rotate_minus_90_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Rotate image -90 degrees."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        float r = ui->uiView->getRotation();
        r -= 90.F;
        if (r == -270.F)
            r = 90.F;
        ui->uiView->setRotation(r);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    static void toggle_channel(ViewerUI* ui, const timeline::Channels channel)
    {
        App* app = ui->app;
        timeline::DisplayOptions o = app->displayOptions();
        if (o.channels == channel)
        {
            o.channels = timeline::Channels::Color;
        }
        else
        {
            o.channels = channel;
        }
        app->setDisplayOptions(o);
        ui->uiView->updateDisplayOptions();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_red_channel_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Show the red channel of the "
                                          "layer."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const timeline::Channels channel = timeline::Channels::Red;
        toggle_channel(ui, channel);
    }

    void toggle_green_channel_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Show the green channel of the "
                                          "layer."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const timeline::Channels channel = timeline::Channels::Green;
        toggle_channel(ui, channel);
    }

    void toggle_blue_channel_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Show the blue channel of the "
                                          "layer."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const timeline::Channels channel = timeline::Channels::Blue;
        toggle_channel(ui, channel);
    }

    void toggle_alpha_channel_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Show the alpha channel of the "
                                          "layer."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const timeline::Channels channel = timeline::Channels::Alpha;
        toggle_channel(ui, channel);
    }

    void toggle_lumma_channel_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Show the combined lumma channel of "
                                          "the layer."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const timeline::Channels channel = timeline::Channels::Lumma;
        toggle_channel(ui, channel);
    }

    void toggle_color_channel_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Show the RGB channel of the "
                                          "layer."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const timeline::Channels channel = timeline::Channels::Color;
        toggle_channel(ui, channel);
    }

    void toggle_normalize_image_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Normalize the image to be "
                                          "between 0 and 1."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::DisplayOptions o = ui->app->displayOptions();
        o.normalize.enabled = !o.normalize.enabled;
        ui->app->setDisplayOptions(o);
        refresh_media_cb(m, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_ignore_chromaticities_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Ignore OpenEXR chromaticities if "
                                          "present."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::DisplayOptions o = ui->app->displayOptions();
        o.ignoreChromaticities = !o.ignoreChromaticities;
        ui->app->setDisplayOptions(o);
        refresh_media_cb(m, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_invalid_values_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Show values below 0 and above 1 as "
                                          "red pixels"));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::DisplayOptions o = ui->app->displayOptions();
        o.invalidValues ^= 1;
        ui->app->setDisplayOptions(o);
        refresh_media_cb(m, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_hdr_peak_detection_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle HDR peak detection to adjust the movie's luminosity while playing."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::HDROptions o = ui->uiView->getHDROptions();
        o.peak_detection ^= 1;
        ui->uiView->setHDROptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void select_hdr_tonemap_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Select Tonemap algorithm."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const Fl_Menu_Item* item = m->mvalue();
        const std::string algorithm = item->label();

        int idx = 0;
        for (const auto& entry : timeline::getHDRTonemapAlgorithmLabels())
        {
            if (entry == algorithm)
                break;
            ++idx;
        }

        timeline::HDROptions o = ui->uiView->getHDROptions();
        o.algorithm = static_cast<timeline::HDRTonemapAlgorithm>(idx);
        ui->uiView->setHDROptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void select_hdr_gamut_mapping_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Select Gamut mapping algorithm."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const Fl_Menu_Item* item = m->mvalue();
        const std::string algorithm = item->label();

        int idx = 0;
        for (const auto& entry : timeline::getHDRGamutMappingLabels())
        {
            if (entry == algorithm)
                break;
            ++idx;
        }

        timeline::HDROptions o = ui->uiView->getHDROptions();
        o.gamutMapping = static_cast<timeline::HDRGamutMapping>(idx);
        ui->uiView->setHDROptions(o);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_fullscreen_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggles Fullscreen Mode."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        MyViewport* view = ui->uiView;
        bool active = !view->getFullScreenMode();
        ui->uiView->setFullScreenMode(active);


        // These are needed to clean the resources and avoid
        // OpenGL flickering.
        ui->uiView->refresh();
        ui->uiView->valid(0);
        ui->uiTimeline->refresh();
        ui->uiTimeline->valid(0);

#ifdef MRV2_NETWORK
        bool send = ui->uiPrefs->SendUI->value();
        if (send)
            tcp->pushMessage("Fullscreen", active);
#endif

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_presentation_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggles Presentation Mode."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        MyViewport* view = ui->uiView;

        const bool presentation = !view->getPresentationMode();
        view->setPresentationMode(presentation);


        // These are needed to clean the resources and avoid
        // OpenGL flickering.
        ui->uiView->refresh();
        ui->uiView->valid(0);
        ui->uiTimeline->refresh();
        ui->uiTimeline->valid(0);

#ifdef MRV2_NETWORK
        bool send = ui->uiPrefs->SendUI->value();
        if (send)
            tcp->pushMessage("Presentation", presentation);
#endif

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_float_on_top_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggles Window to Float above "
                                          "others."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        bool active = true;
        const Fl_Menu_Item* item = m->mvalue();
        if (!item->value())
            active = false;
        ui->uiMain->always_on_top(active);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_secondary_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggles a Secondary Window."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        MainWindow* window;
        MyViewport* view;

        if (ui->uiSecondary)
        {
            window = ui->uiSecondary->window();
        }
        else
        {
            ui->uiSecondary = new SecondaryWindow(ui);
            window = ui->uiSecondary->window();
        }

        view = ui->uiSecondary->viewport();
        if (window->visible())
        {
            window->hide();
            ui->uiView->take_focus();

            // These are needed to clean the resources and avoid
            // OpenGL flickering.
            ui->uiView->refresh();
            ui->uiView->valid(0);
            ui->uiTimeline->refresh();
            ui->uiTimeline->valid(0);
        }
        else
        {
            App* app = ui->app;
            view->setContext(app->getContext());
            view->setOCIOOptions(ui->uiView->getOCIOOptions());
            view->setLUTOptions(app->lutOptions());
            timeline::ImageOptions imageOptions = app->imageOptions();
            timeline::DisplayOptions displayOptions = app->displayOptions();
            view->setImageOptions({imageOptions});
            view->setDisplayOptions({displayOptions});
            auto model = app->filesModel();
            view->setCompareOptions(model->observeCompareOptions()->get());
            view->setTimelinePlayer(ui->uiView->getTimelinePlayer());
            window->show();

            bool value = ui->uiPrefs->SecondaryOnTop->value();
            window->always_on_top(value);

            view->frameView();
            view->redraw();
        }
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_secondary_float_on_top_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Secondary Window to Float above others."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        if (!ui->uiSecondary || !ui->uiSecondary->window()->visible())
        {
            item->clear();
            return;
        }

        bool active = true;
        if (!item->value())
            active = false;
        ui->uiSecondary->window()->always_on_top(active);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_click_through(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Mouse clicks are delivered to the OS windows below.  Used with transparency."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        bool value = !ui->uiMain->get_click_through();
        ui->uiMain->set_click_through(value);
    }

    void more_ui_transparency(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Make UI more transparent."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        int alpha = ui->uiMain->get_alpha();
        alpha -= 5;
        ui->uiMain->set_alpha(alpha);
    }

    void less_ui_transparency(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Make UI less transparent."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        int alpha = ui->uiMain->get_alpha();
        alpha += 5;
        ui->uiMain->set_alpha(alpha);
    }

    void toggle_one_panel_only_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Only allow one side panel at a "
                                          "time."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        panel::onlyOne(!panel::onlyOne());
    }

    void show_window_cb(const std::string& label, ViewerUI* ui)
    {
        Fl_Window* w = nullptr;

        const WindowCallback* wc = kWindowCallbacks;
        for (; wc->name; ++wc)
        {
            if (label == wc->name || label == _(wc->name))
            {
                if (wc->callback)
                {
                    wc->callback(nullptr, ui);
                    return;
                }
            }
        }

        if (label == _("Preferences"))
            w = ui->uiPrefs->uiMain;
        else if (label == _("Hotkeys"))
            w = ui->uiHotkey->uiMain;
        else if (label == _("About"))
            w = ui->uiAbout->uiMain;
        else
        {
#ifndef TLRENDER_USD
            if (label == "USD")
                return;
#endif
            LOG_ERROR("Callbacks: Unknown window " << label);
            return; // Unknown window
        }

        if (!w || w->visible())
            return;

        w->show();
        w->callback(
            [](Fl_Widget* o, void* data)
            {
                ViewerUI* ui = static_cast< ViewerUI* >(data);
                o->hide();
                ui->uiMain->fill_menu(ui->uiMenuBar);
            },
            ui);
    }

    void window_cb(Fl_Menu_* m, void* data)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
        case FL_REASON_LOST_FOCUS:
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        std::string label_with_tab = item->text;
        auto label = label_with_tab;
        if (label_with_tab[label_with_tab.size() - 1] == '\t')
            label = label_with_tab.substr(0, label_with_tab.size() - 1);
        show_window_cb(label, App::ui);
    }

    void about_cb(Fl_Widget* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            App::ui->uiStatusBar->message(_("Show About Window."));
            return;
        case FL_REASON_LOST_FOCUS:
            App::ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        show_window_cb(_("About"), ui);
    }

    bool has_tools_grp = true, has_menu_bar = true, has_top_bar = true,
         has_bottom_bar = true, has_pixel_bar = true, has_status_bar = true,
         has_dock_grp = false, has_preferences_window = false,
         has_hotkeys_window = false, has_about_window = false;

    void save_ui_state(ViewerUI* ui, Fl_Group* bar)
    {
        if (ui->uiView->getPresentationMode())
            return;

        if (bar == ui->uiMenuGroup)
            has_menu_bar = ui->uiMenuGroup->visible();
        else if (bar == ui->uiTopBar)
            has_top_bar = ui->uiTopBar->visible();
        else if (bar == ui->uiBottomBar)
            has_bottom_bar = ui->uiBottomBar->visible();
        else if (bar == ui->uiPixelBar)
            has_pixel_bar = ui->uiPixelBar->visible();
        else if (bar == ui->uiStatusGroup)
            has_status_bar = ui->uiStatusGroup->visible();
        else if (bar == ui->uiToolsGroup)
            has_tools_grp = ui->uiToolsGroup->visible();
        else if (bar == ui->uiDockGroup)
            has_dock_grp = ui->uiDockGroup->visible();
    }

    void save_ui_state(ViewerUI* ui)
    {
        save_edit_mode_state(ui);

        if (ui->uiView->getPresentationMode())
            return;

        has_menu_bar = ui->uiMenuGroup->visible();
        has_top_bar = ui->uiTopBar->visible();
        has_bottom_bar = ui->uiBottomBar->visible();
        has_pixel_bar = ui->uiPixelBar->visible();
        has_status_bar = ui->uiStatusGroup->visible();
        has_tools_grp = ui->uiToolsGroup->visible();
        has_dock_grp = ui->uiDockGroup->visible();

        has_preferences_window = ui->uiPrefs->uiMain->visible();
        has_hotkeys_window = ui->uiHotkey->uiMain->visible();
        has_about_window = ui->uiAbout->uiMain->visible();
    }

    void hide_ui_state(ViewerUI* ui)
    {
        int W = ui->uiMain->w();
        int H = ui->uiMain->h();

        if (has_tools_grp)
        {
            ui->uiToolsGroup->hide();
        }

        if (has_bottom_bar)
        {
            ui->uiBottomBar->hide();
            set_edit_mode_cb(EditMode::kNone, ui);
        }
        if (has_pixel_bar)
        {
            ui->uiPixelBar->hide();
        }
        if (has_top_bar)
        {
            ui->uiTopBar->hide();
        }
        if (has_menu_bar)
        {
            ui->uiMenuGroup->hide();
        }
        if (has_status_bar)
        {
            ui->uiStatusGroup->hide();
        }
        if (has_dock_grp)
        {
            ui->uiDockGroup->hide();
        }

        if (has_preferences_window)
            ui->uiPrefs->uiMain->hide();
        if (has_hotkeys_window)
            ui->uiHotkey->uiMain->hide();
        if (has_about_window)
            ui->uiAbout->uiMain->hide();

        PanelGroup::hide_all();

        ui->uiRegion->layout();
        ui->uiViewGroup->layout();
    }

    void toggle_action_tool_bar(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            App::ui->uiStatusBar->message(_("Toggle Action Dock (Annotations/Edit tools)."));
            return;
        case FL_REASON_LOST_FOCUS:
            App::ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Group* bar = ui->uiToolsGroup;

        if (bar->visible())
            bar->hide();
        else
            bar->show();

        save_ui_state(ui, bar);

#ifdef MRV2_NETWORK
        bool send = ui->uiPrefs->SendUI->value();
        if (send)
            tcp->pushMessage("Action Bar", (bool)bar->visible());
#endif

        ui->uiViewGroup->layout();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_ui_bar(ViewerUI* ui, Fl_Group* const bar)
    {
        if (bar->visible())
        {
            bar->hide();
        }
        else
        {
            bar->show();
        }

        ui->uiRegion->layout();

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_menu_bar(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Menu Bar."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        toggle_ui_bar(ui, ui->uiMenuGroup);
        save_ui_state(ui, ui->uiMenuGroup);

#ifdef MRV2_NETWORK
        bool send = ui->uiPrefs->SendUI->value();
        if (send)
            tcp->pushMessage("Menu Bar", (bool)ui->uiMenuGroup->visible());
#endif
    }

    void toggle_top_bar(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Top Bar."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        toggle_ui_bar(ui, ui->uiTopBar);
        save_ui_state(ui, ui->uiTopBar);

#ifdef MRV2_NETWORK
        bool send = ui->uiPrefs->SendUI->value();
        if (send)
            tcp->pushMessage("Top Bar", (bool)ui->uiTopBar->visible());
#endif
    }

    void toggle_pixel_bar(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Pixel Bar."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        toggle_ui_bar(ui, ui->uiPixelBar);
        save_ui_state(ui, ui->uiPixelBar);

#ifdef MRV2_NETWORK
        bool send = ui->uiPrefs->SendUI->value();
        if (send)
            tcp->pushMessage("Pixel Bar", (bool)ui->uiPixelBar->visible());
#endif
    }

    void toggle_timeline_bar(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Timeline Bar."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        toggle_ui_bar(ui, ui->uiBottomBar);
        save_ui_state(ui, ui->uiBottomBar);
        if (ui->uiBottomBar->visible())
        {
            set_edit_mode_cb(previousEditMode, ui);
        }
        else
        {
            set_edit_mode_cb(EditMode::kNone, ui);
        }

#ifdef MRV2_NETWORK
        bool send = ui->uiPrefs->SendUI->value();
        if (send)
            tcp->pushMessage("Bottom Bar", (bool)ui->uiBottomBar->visible());
#endif
    }

    void toggle_status_bar(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Status Bar (this bar)."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        toggle_ui_bar(ui, ui->uiStatusGroup);
        save_ui_state(ui, ui->uiStatusGroup);

#ifdef MRV2_NETWORK
        bool send = ui->uiPrefs->SendUI->value();
        if (send)
            tcp->pushMessage("Status Bar", (bool)ui->uiStatusGroup->visible());
#endif
    }

    void restore_ui_state(ViewerUI* ui)
    {
        ui->uiMain->border(1);
        
        if (has_menu_bar)
        {
            if (!ui->uiMenuGroup->visible())
            {
                ui->uiMain->fill_menu(ui->uiMenuBar);
                ui->uiMenuGroup->show();
            }
        }

        if (has_top_bar)
        {
            if (!ui->uiTopBar->visible())
            {
                ui->uiTopBar->show();
            }
        }

        if (has_bottom_bar)
        {
            if (!ui->uiBottomBar->visible())
            {
                ui->uiBottomBar->show();
                set_edit_mode_cb(EditMode::kSaved, ui);
            }
        }

        if (has_pixel_bar)
        {
            if (!ui->uiPixelBar->visible())
            {
                ui->uiPixelBar->show();
            }
        }

        if (has_status_bar)
        {
            if (!ui->uiStatusGroup->visible())
            {
                ui->uiStatusGroup->show();
            }
        }

        if (has_tools_grp)
        {
            if (!ui->uiToolsGroup->visible())
            {
                ui->uiToolsGroup->show();
            }
        }

        if (has_dock_grp)
        {
            if (!ui->uiDockGroup->visible())
            {
                ui->uiDockGroup->show();
            }
        }

        ui->uiRegion->layout();
        ui->uiViewGroup->layout();

        if (has_bottom_bar)
        {
            set_edit_mode_cb(editMode, ui);
        }

        if (has_preferences_window)
            ui->uiPrefs->uiMain->show();
        if (has_hotkeys_window)
            ui->uiHotkey->uiMain->show();
        if (has_about_window)
            ui->uiAbout->uiMain->show();

        ui->uiView->frameView();

        PanelGroup::show_all();
    }

    HUDUI* hudClass = nullptr;

    void hud_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Show HUD Options."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        if (!hudClass)
        {
            MyViewport* view = ui->uiView;
            Fl_Group::current(view);
            hudClass = new HUDUI(view);
        }
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void frame_view_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggles auto framing of the view."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        auto view = ui->uiView;
        view->setFrameView(item->value());
        if (ui->uiSecondary && ui->uiSecondary->viewport())
        {
            view = ui->uiSecondary->viewport();
            view->setFrameView(item->value());
        }
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_safe_areas_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle TV Safe Areas."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        bool checked = !ui->uiView->getSafeAreas();
        ui->uiView->setSafeAreas(checked);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_data_window_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle the display of OpenEXR's "
                                          "Data Window."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        bool checked = !ui->uiView->getDataWindow();
        ui->uiView->setDataWindow(checked);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_ignore_display_window_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Ignore the OpenEXR Display "
                                          "Window."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        bool checked = !ui->uiView->getIgnoreDisplayWindow();
        ui->uiView->setIgnoreDisplayWindow(checked);
        refresh_media_cb(m, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_display_window_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle the display of OpenEXR's "
                                          "Display Window."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }

        bool checked = !ui->uiView->getDisplayWindow();
        ui->uiView->setDisplayWindow(checked);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void masking_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set the Film Cropping Mask."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        // Find offset of View/Mask submenu
        int offset = w->find_index(_("View/Mask")) + 1;

        int idx = w->value() - offset;
        float mask = kCrops[idx];
        ui->uiView->setMask(mask);
    }

    // Playback callbacks
    void play_forwards_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Play Forward."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->uiView->playForwards();
    }

    void play_backwards_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Play Backward."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->uiView->playBackwards();
    }

    void stop_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Stop Playback."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->uiView->stop();
    }

    void toggle_playback_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Playback."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->uiView->togglePlayback();
    }

    // In/Out point callbacks
    void playback_set_in_point_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set In Point."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifdef __EMSCRIPTEN__
        auto c = ui;
#else
        TimelineClass* c = ui->uiTimeWindow;
#endif
        c->uiStartButton->value(!c->uiStartButton->value());
        c->uiStartButton->do_callback();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void playback_set_out_point_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set Out Point."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifdef __EMSCRIPTEN__
        auto c = ui;
#else
        TimelineClass* c = ui->uiTimeWindow;
#endif
        c->uiEndButton->value(!c->uiEndButton->value());
        c->uiEndButton->do_callback();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void playback_toggle_in_out_points_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle In and Out Points."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        static OTIO_NS::TimeRange inOut = time::invalidTimeRange;

        auto player = ui->uiView->getTimelinePlayer();
        if (!player) return;

#ifdef __EMSCRIPTEN__
        auto c = ui;
#else
        TimelineClass* c = ui->uiTimeWindow;
#endif
        const OTIO_NS::TimeRange& inOutRange = player->inOutRange();
        const OTIO_NS::TimeRange& timeRange = player->timeRange();
        if (timeRange != inOutRange)
        {
            inOut = inOutRange;
            c->uiStartButton->value(false);
            c->uiStartButton->do_callback();
            c->uiEndButton->value(false);
            c->uiEndButton->do_callback();
        }
        else
        {
            if (inOut == time::invalidTimeRange)
            {
                player->setInOutRange(timeRange);
                c->uiStartButton->value(false);
                c->uiStartButton->do_callback();
                c->uiEndButton->value(false);
                c->uiEndButton->do_callback();
            }
            else
            {
                player->setInOutRange(inOut);
                c->uiStartFrame->setTime(inOut.start_time());
                c->uiStartButton->value(true);
                c->uiEndFrame->setTime(inOut.end_time_exclusive());
                c->uiEndButton->value(true);
            }
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);

    }

    static void playback_loop_mode(ViewerUI* ui, timeline::Loop mode)
    {
#ifdef __EMSCRIPTEN__
        auto c = ui;
#else
        TimelineClass* c = ui->uiTimeWindow;
#endif
        c->uiLoopMode->value((int)mode);
        c->uiLoopMode->do_callback();
    }

    void playback_loop_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Loop Mode."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        playback_loop_mode(ui, timeline::Loop::Loop);
    }
    void playback_once_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Play Once Mode."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        playback_loop_mode(ui, timeline::Loop::Once);
    }
    void playback_ping_pong_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Play Ping-Pong Mode."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        playback_loop_mode(ui, timeline::Loop::PingPong);
    }

    // OCIO callbacks
    void attach_ocio_ics_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Select OCIO Input Color Space."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        mrv::PopupMenu* w = ui->uiICS;
        std::string ret =
            make_ocio_chooser(w->label(), OCIOBrowser::kInputColorSpace);
        if (ret.empty())
            return;

        for (size_t i = 0; i < w->children(); ++i)
        {
            const Fl_Menu_Item* o = w->child(i);
            if (!o || !o->label())
                continue;

            if (ret == o->label())
            {
                w->copy_label(o->label());
                w->value(i);
                w->do_callback();
                ui->uiView->redraw();
                break;
            }
        }
    }

    OCIOPresetsUI* OCIOPresetsClass = nullptr;

    void ocio_presets_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Bring up OCIO presets window."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        if (!OCIOPresetsClass)
        {
            MyViewport* view = ui->uiView;
            Fl_Group::current(view);
            OCIOPresetsClass = new OCIOPresetsUI();
        }
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_ocio_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle OpenColorIO (OCIO)."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        timeline::OCIOOptions options = ui->uiView->getOCIOOptions();
        options.enabled = !options.enabled;
        ui->uiView->setOCIOOptions(options);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_ocio_topbar_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle between OCIO and "
                                          "Colors topbar."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        if (ui->uiOCIO->visible())
        {
            ui->uiOCIO->hide();
            ui->uiCOLORS->show();
        }
        else
        {
            ui->uiOCIO->show();
            ui->uiCOLORS->hide();
        }
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void current_ocio_ics_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Current OCIO Input Color Space."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const Fl_Menu_Item* selected = m->mvalue();
        char pathname[1024];
        int ret = m->item_pathname(pathname, 1024, selected);
        if (ret != 0)
            return;

        const std::string& colorSpace = _("OCIO/     Input Color Space");
        std::string ics = pathname;
        size_t pos = ics.find(colorSpace);
        if (pos != std::string::npos)
        {
            ics = ics.substr(pos + colorSpace.size() + 1, ics.size());
            ocio::setIcs(ics);
        }
    }

    void current_ocio_look_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Current OCIO Look."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const Fl_Menu_Item* selected = m->mvalue();
        char pathname[1024];
        int ret = m->item_pathname(pathname, 1024, selected);
        if (ret != 0)
            return;

        const std::string& colorSpace = _("OCIO/     Look");
        std::string look = pathname;
        size_t pos = look.find(colorSpace);
        if (pos != std::string::npos)
        {
            look = look.substr(pos + colorSpace.size() + 1, look.size());
            ocio::setLook(look);
        }
    }

    void monitor_ocio_view_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Current OCIO Display / View for monitor."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        int monitorId = -1;
        const Fl_Menu_Item* selected = m->mvalue();
        char pathname[1024];
        int ret = m->item_pathname(pathname, 1024, selected);
        if (ret != 0)
            return;

        // Remove monitor name from menu pathname.
        int numMonitors = Fl::screen_count();
        std::string combined = pathname;
        for (int i = 0; i < numMonitors; ++i)
        {
            const std::string& monitorName = desktop::monitorName(i);

            int idx = combined.find(monitorName);
            if (idx == std::string::npos)
                continue;

            monitorId = i;
            combined =
                combined.substr(idx + monitorName.size() + 1, combined.size());
            break;
        }

        // Split combined display/view into separate parts.
        timeline::OCIOOptions o;
        ocio::splitView(combined, o.display, o.view);
        if (numMonitors == 1)
        {
            // If only one monitor, update main UI.
            ocio::setView(combined);
        }
        else
        {
            // Set the display and view for this monitor.
            ui->uiView->setOCIOOptions(monitorId, o);
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void all_monitors_ocio_view_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Current OCIO Display / View for all monitors."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        // Get item selected
        const Fl_Menu_Item* selected = m->mvalue();
        char pathname[1024];
        int ret = m->item_pathname(pathname, 1024, selected);
        if (ret != 0)
            return;

        // Change all monitors
        static std::string allMonitors = _("All Monitors");
        int numMonitors = Fl::screen_count();
        std::string combined = pathname;

        int idx = combined.find(allMonitors);
        if (idx == std::string::npos)
            return;

        combined =
            combined.substr(idx + allMonitors.size() + 1, combined.size());

        for (int i = 0; i < numMonitors; ++i)
        {
            // Split combined display/view into separate parts.
            timeline::OCIOOptions o;
            ocio::splitView(combined, o.display, o.view);
            ui->uiView->setOCIOOptions(i, o);
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void video_levels_from_file_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Video Levels from video clip."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        App* app = ui->app;
        timeline::ImageOptions o = app->imageOptions();
        o.videoLevels = timeline::InputVideoLevels::FromFile;
        app->setImageOptions(o);

        timeline::DisplayOptions d = app->displayOptions();
        d.videoLevels = image::VideoLevels::FullRange;
        app->setDisplayOptions(d);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void video_levels_legal_range_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Video Levels Legal Range for SDR."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        App* app = ui->app;
        timeline::ImageOptions o = app->imageOptions();
        o.videoLevels = timeline::InputVideoLevels::LegalRange;
        app->setImageOptions(o);

        timeline::DisplayOptions d = app->displayOptions();
        d.videoLevels = image::VideoLevels::LegalRange;
        app->setDisplayOptions(d);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void video_levels_legal_range_hdr_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Video Levels Legal Range for HDR."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        App* app = ui->app;
        timeline::ImageOptions o = app->imageOptions();
        o.videoLevels = timeline::InputVideoLevels::LegalRange;
        app->setImageOptions(o);

        timeline::DisplayOptions d = app->displayOptions();
        d.videoLevels = image::VideoLevels::LegalRange;
        app->setDisplayOptions(d);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void video_levels_full_range_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Video Levels Full Range."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        App* app = ui->app;
        timeline::ImageOptions o = app->imageOptions();
        o.videoLevels = timeline::InputVideoLevels::FullRange;
        app->setImageOptions(o);

        timeline::DisplayOptions d = app->displayOptions();
        d.videoLevels = image::VideoLevels::FullRange;
        app->setDisplayOptions(d);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void alpha_blend_none_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("No Alpha Blend."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        App* app = ui->app;
        timeline::ImageOptions o = app->imageOptions();
        o.alphaBlend = timeline::AlphaBlend::kNone;
        app->setImageOptions(o);
    }

    void alpha_blend_straight_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Straight Alpha Blend."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        App* app = ui->app;
        timeline::ImageOptions o = app->imageOptions();
        o.alphaBlend = timeline::AlphaBlend::Straight;
        app->setImageOptions(o);
    }

    void alpha_blend_premultiplied_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Premultiplied Alpha Blend."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        App* app = ui->app;
        timeline::ImageOptions o = app->imageOptions();
        o.alphaBlend = timeline::AlphaBlend::Premultiplied;
        app->setImageOptions(o);
    }

    void start_frame_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Start Frame."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->uiView->startFrame();
    }

    void end_frame_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to End Frame."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->uiView->endFrame();
    }

    void next_frame_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Next Frame."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->uiView->frameNext();
    }

    void previous_frame_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Previous Frame."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        ui->uiView->framePrev();
    }

    void next_second_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go Forwards 10 Seconds."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;
        auto time = player->currentTime();
        time += OTIO_NS::RationalTime(10.0, 1.0).rescaled_to(time.rate());
        player->seek(time);
    }

    void previous_second_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go Backwards 10 Seconds."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;
        auto time = player->currentTime();
        time -= OTIO_NS::RationalTime(10.0, 1.0).rescaled_to(time.rate());
        player->seek(time);
    }

    void toggle_otio_clip_in_out_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle In / Out for the OTIO "
                                          "clip."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const auto timeRange = player->timeRange();
        const auto time = player->currentTime() - timeRange.start_time();
        const auto timeline = player->getTimeline();
        const auto tracks = timeline->video_tracks();
        const auto track = tracks[0];

        const auto item =
            OTIO_NS::dynamic_retainer_cast<OTIO_NS::Item>(track->child_at_time(time));
        if (!item)
        {
            return;
        }

        const auto& inOutRange = player->inOutRange();
        auto trimmedRange = item->trimmed_range_in_parent().value();

        if (timeRange != inOutRange)
        {
            trimmedRange = timeRange;
        }

        auto rate = track->duration().rate();

        OTIO_NS::TimeRange range(
            trimmedRange.start_time().rescaled_to(rate) +
            timeRange.start_time(),
            trimmedRange.duration().rescaled_to(rate));

        range = OTIO_NS::TimeRange::range_from_start_end_time(
            range.start_time().round(),
            range.end_time_exclusive().round());
        player->setInOutRange(range);

#ifdef __EMSCRIPTEN__
        auto c = ui;
#else
        TimelineClass* c = ui->uiTimeWindow;
#endif
        c->uiStartButton->value(!c->uiStartButton->value());
        c->uiEndButton->value(!c->uiEndButton->value());
        c->uiStartFrame->setTime(range.start_time());
        c->uiEndFrame->setTime(range.end_time_exclusive());

        ui->uiTimeline->redraw();
    }

    void next_clip_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Next OTIO clip."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const auto startTime = player->timeRange().start_time();
        const auto time = player->currentTime() - startTime;
        const auto timeline = player->getTimeline();
        auto tracks = timeline->video_tracks();
        if (tracks.empty())
            tracks = timeline->audio_tracks();
        if (tracks.empty())
            return;
        const auto track = tracks[0];

        const auto item =
            OTIO_NS::dynamic_retainer_cast<OTIO_NS::Item>(track->child_at_time(time));
        if (!item)
            return;

        int index = track->index_of_child(item) + 1;
        if (index >= track->children().size())
            index = 0;
        const auto child = track->children()[index];
        const auto next_item = OTIO_NS::dynamic_retainer_cast<OTIO_NS::Item>(child);
        if (!next_item)
            return;
        const auto range = next_item->trimmed_range_in_parent().value();
        const auto next_time = range.start_time() + startTime;
        player->seek(next_time);
    }

    void previous_clip_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Previous OTIO clip."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const auto startTime = player->timeRange().start_time();
        const auto time = player->currentTime() - startTime;
        const auto timeline = player->getTimeline();
        auto tracks = timeline->video_tracks();
        if (tracks.empty())
            tracks = timeline->audio_tracks();
        if (tracks.empty())
            return;
        const auto track = tracks[0];

        const auto item =
            OTIO_NS::dynamic_retainer_cast<OTIO_NS::Item>(track->child_at_time(time));
        if (!item)
            return;

        int index = track->index_of_child(item) - 1;
        if (index < 0)
            index = track->children().size() - 1;
        const auto child = track->children()[index];
        const auto prev_item = OTIO_NS::dynamic_retainer_cast<OTIO_NS::Item>(child);
        if (!prev_item)
            return;
        const auto range = prev_item->trimmed_range_in_parent().value();
        const auto prev_time = range.start_time() + startTime;
        player->seek(prev_time);
    }

    void previous_annotation_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Previous Annotation Point."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const auto& view = ui->uiView;
        const auto& player = view->getTimelinePlayer();
        if (!player)
            return;
        auto currentTime = player->currentTime().round();
        std::vector< OTIO_NS::RationalTime > times = player->getAnnotationTimes();
        std::sort(
            times.begin(), times.end(), std::greater<OTIO_NS::RationalTime>());
        for (const auto& time : times)
        {
            const auto& roundedTime = time.round();
            if (roundedTime < currentTime)
            {
                view->stop();
                player->seek(time);
                return;
            }
        }
        // If no next annotation was found, look to the first annotation
        if (!times.empty())
        {
            view->stop();
            player->seek(times[0]);
        }
    }

    void next_annotation_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Next Annotation Point."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const auto& view = ui->uiView;
        const auto& player = view->getTimelinePlayer();
        if (!player)
            return;
        const auto& currentTime = player->currentTime().round();
        std::vector< OTIO_NS::RationalTime > times = player->getAnnotationTimes();
        std::sort(times.begin(), times.end());
        for (const auto& time : times)
        {
            const auto& roundedTime = time.round();
            if (roundedTime > currentTime)
            {
                view->stop();
                player->seek(time);
                return;
            }
        }
        // If no next annotation was found, look to the first annotation
        if (!times.empty())
        {
            view->stop();
            player->seek(times[0]);
        }
    }

    void toggle_visible_annotation_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Annotation Visibility."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        bool value = !ui->uiView->getShowAnnotations();
        ui->uiView->setShowAnnotations(value);
        ui->uiView->redrawWindows();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void annotation_clear_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Clear Annotation for Current "
                                          "Frame."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

#ifdef MRV2_NETWORK
        if (ui->uiPrefs->SendAnnotations->value())
            tcp->pushMessage("Clear Frame Annotations", 0);
#endif

        player->clearFrameAnnotation();
        ui->uiView->updateUndoRedoButtons();
        ui->uiTimeline->redraw();
        ui->uiView->redrawWindows();
    }

    void annotation_clear_all_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Clear Annotations for ALL "
                                          "Frames."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        int ok = fl_choice(
            _("You are about to clear all annotations.  You can still undo "
              "the operation right after. "
              "Do you want to continue?"),
            _("No"), _("Yes"), NULL, NULL);
        if (!ok)
            return;

#ifdef MRV2_NETWORK
        if (ui->uiPrefs->SendAnnotations->value())
            tcp->pushMessage("Clear All Annotations", 0);
#endif

        player->clearAllAnnotations();
        ui->uiView->updateUndoRedoButtons();
        ui->uiTimeline->redraw();
        ui->uiView->redrawWindows();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void timeline_waveforms_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Waveforms in Timeline "
                                          "Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.waveforms = false;

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineItemOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_waveforms_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Waveforms in Timeline "
                                          "Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.waveforms ^= true;

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineItemOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_thumbnails_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("No Thumbnails in Timeline "
                                          "Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.thumbnails ^= true;

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineItemOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_editable_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Editing in Timeline "
                                          "Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        bool editable = (bool)item->value();
        ui->uiTimeline->setEditable(editable);
        set_edit_button(mrv::editMode, ui);

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineEditable";
        msg["value"] = editable;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_edit_associated_clips_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Editing clips or transitions in several tracks when they match start/end."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        auto options = ui->uiTimeline->getItemOptions();
        options.editAssociatedClips = item->value();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineItemOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setItemOptions(options);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void timeline_frame_view_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Frame Timeline View."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "Timeline/FrameView";
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->frameView();
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_scroll_to_current_frame_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Scrolling in Timeline "
                                          "Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        bool value = item->value();
        auto settings = ui->app->settings();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "Timeline/ScrollToCurrentFrame";
        msg["value"] = value;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        settings->setValue("Timeline/ScrollToCurrentFrame", value);
        ui->uiTimeline->setScrollToCurrentFrame(value);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_track_info_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Track Information in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        auto options = ui->uiTimeline->getDisplayOptions();
        options.trackInfo = item->value();
        auto settings = ui->app->settings();
        settings->setValue("Timeline/TrackInfo", options.trackInfo);

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_clip_info_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Clip Information in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        auto options = ui->uiTimeline->getDisplayOptions();
        options.clipInfo = item->value();
        auto settings = ui->app->settings();
        settings->setValue("Timeline/ClipInfo", options.clipInfo);

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_effects_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Effects in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        auto options = ui->uiTimeline->getDisplayOptions();
        options.effects = item->value();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_markers_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Markers in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        auto options = ui->uiTimeline->getDisplayOptions();
        options.markers = item->value();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_active_track_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Track in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        std::string track = item->label();

        size_t startIndex = track.find("#");
        if (startIndex == std::string::npos)
            return;

        size_t endIndex = track.find("-");
        size_t len = endIndex - startIndex - 2;
        unsigned trackIndex = std::stoul(track.substr(startIndex + 1, len)) - 1;
        toggleTrack(trackIndex, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_timeline_transitions_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Transitions in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        auto options = ui->uiTimeline->getDisplayOptions();
        options.transitions = item->value();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void timeline_media_reference_key_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Select OTIO's Media Reference "
                                          "Key."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player) return;

        Fl_Menu_Item* item = const_cast< Fl_Menu_Item* >(m->mvalue());
        const std::string key = item->label();

        const auto& timeline = player->timeline();
        if (!timeline) return;

        timeline->setMediaReferenceKey(key);
        player->clearCache();
        ui->uiTimeline->setTimelinePlayer(nullptr);
        ui->uiTimeline->setTimelinePlayer(player);
        ui->uiView->redrawWindows();

        auto Aitem = ui->app->filesModel()->observeA()->get();
        Aitem->mediaReferenceKey = key;
        panel::refreshThumbnails();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setMediaReferenceKey";
        msg["value"] = key;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

    }

    void timeline_thumbnails_small_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set Small Thumbnails in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.thumbnails = true;
        options.thumbnailHeight = timelineui::kThumbnailSmall *
                                  ui->uiView->pixels_per_unit();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void timeline_thumbnails_medium_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set Medium Thumbnails in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.thumbnails = true;
        options.thumbnailHeight = timelineui::kThumbnailMedium *
                                  ui->uiView->pixels_per_unit();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void timeline_thumbnails_large_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set Large Thumbnails in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.thumbnails = true;
        options.thumbnailHeight = timelineui::kThumbnailLarge *
                                  ui->uiView->pixels_per_unit();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }


    void timeline_waveforms_small_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set Small Waveforms in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.waveforms = true;
        options.waveformHeight = timelineui::kWaveformSmall *
                                 ui->uiView->pixels_per_unit();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void timeline_waveforms_medium_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set Medium Waveforms in Timeline Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.waveforms = true;
        options.waveformHeight = timelineui::kWaveformMedium *
                                 ui->uiView->pixels_per_unit();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void timeline_waveforms_large_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set Large Waveforms in Timeline "
                                       "Viewport."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto options = ui->uiTimeline->getDisplayOptions();
        options.waveforms = true;
        options.waveformHeight = timelineui::kWaveformLarge *
                                 ui->uiView->pixels_per_unit();

#ifdef MRV2_NETWORK
        Message msg;
        msg["command"] = "setTimelineDisplayOptions";
        msg["value"] = options;
        if (ui->uiPrefs->SendUI->value())
            tcp->pushMessage(msg);
#endif

        ui->uiTimeline->setDisplayOptions(options);
        if (editMode != EditMode::kTimeline)
            set_edit_mode_cb(EditMode::kFull, ui);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }
















    void update_pen_color(
        Fl_Color c, uint8_t r, uint8_t g, uint8_t b, uint8_t a, ViewerUI* ui)
    {
        SettingsObject* settings = ui->app->settings();
        settings->setValue(kPenColorR, (int)r);
        settings->setValue(kPenColorG, (int)g);
        settings->setValue(kPenColorB, (int)b);
        settings->setValue(kPenColorA, (int)a);
        ui->uiView->updateSelectedShape();

        if (annotationsPanel)
            annotationsPanel->redraw();

        auto w = ui->uiView->getMultilineInput();
        if (!w)
            return;
#ifdef OPENGL_BACKEND
        w->textcolor(c);
        w->redraw();
#endif
#ifdef VULKAN_BACKEND
        w->color = from_fltk_color(c);
        ui->uiView->redrawWindows();
#endif
#ifdef WEBGPU_BACKEND
        w->color = from_fltk_color(c);
        ui->uiView->redrawWindows();
#endif
    }

    image::Color4f from_fltk_color(const Fl_Color& c)
    {
        uint8_t r, g, b;
        Fl::get_color(c, r, g, b);
        image::Color4f color = image::Color4f(r / 255.F, g / 255.F, b / 255.F);
        return color;
    }

    Fl_Color to_fltk_color(const image::Color4f& color)
    {
        Fl_Color c = fl_rgb_color(color.r * 255, color.g * 255, color.b * 255);
        return c;
    }

    image::Color4f get_color_cb(Fl_Color c, ViewerUI* ui)
    {
        uint8_t r, g, b, a = 255;
        Fl::get_color(c, r, g, b);
        image::Color4f color = image::Color4f(r / 255.F, g / 255.F, b / 255.F);

        if (!flmm_color_a_chooser(_("Pick Color"), r, g, b, a))
            return color;

        color = image::Color4f(r / 255.F, g / 255.F, b / 255.F, a / 255.F);
        return color;
    }

    void set_pen_color_cb(Fl_Button* o, ViewerUI* ui)
    {
        uint8_t r, g, b;
        Fl_Color c = o->color();
        Fl::get_color(c, r, g, b);
        float opacity = ui->uiPenOpacity->value();
        uchar a = 255 * opacity;
        if (!flmm_color_a_chooser(_("Pick Draw Color and Alpha"), r, g, b, a))
            return;
        Fl::set_color(c, r, g, b);
        ui->uiPenColor->color(o->color());
        ui->uiPenOpacity->value(a / 255.0F);
        ui->uiPenColor->redraw();
        ui->uiPenOpacity->redraw();

        update_pen_color(c, r, g, b, a, ui);
    }

    void flip_pen_color_cb(Fl_Button* o, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Flip Pen Colors."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        uint8_t r, g, b;
        Fl_Color c = ui->uiOldPenColor->color();
        Fl::get_color(c, r, g, b);
        Fl_Color saved = ui->uiPenColor->color();
        ui->uiPenColor->color(c);
        ui->uiPenColor->redraw();
        ui->uiOldPenColor->color(saved);
        ui->uiOldPenColor->redraw();

        float opacity = ui->uiPenOpacity->value();
        uchar a = 255 * opacity;
        update_pen_color(c, r, g, b, a, ui);

        Fl::get_color(saved, r, g, b);
        SettingsObject* settings = ui->app->settings();
        settings->setValue(kOldPenColorR, (int)r);
        settings->setValue(kOldPenColorG, (int)g);
        settings->setValue(kOldPenColorB, (int)b);
        settings->setValue(kOldPenColorA, (int)a);

        ui->uiView->updateSelectedShape();
    }

    static void image_version_cb(
        ViewerUI* ui, const int sum, const bool first_or_last = false)
    {
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        const auto& annotations = player->getAllAnnotations();
        int layer = ui->uiColorChannel->value();

        const auto& time = player->currentTime();
        const auto& model = ui->app->filesModel();
        const auto& files = model->observeFiles();
        size_t numFiles = files->getSize();
        if (numFiles == 0)
            return;

        auto Aindex = model->observeAIndex()->get();
        const auto& media = files->getItem(Aindex);

        tl::file::Path otioPath = media->path;
        auto clipPath = media->path;
        if (string::compare(
                otioPath.getExtension(), ".otio",
                string::Compare::CaseInsensitive))
        {
            const auto& tags = ui->uiView->getTags();
            auto i = tags.find("otioClipName");
            if (i != tags.end())
            {
                clipPath = tl::file::Path(i->second);
            }
        }

        const std::string& fileName =
            media_version(ui, clipPath, sum, first_or_last, otioPath);
        if (fileName.empty())
            return;

        if (otioPath != clipPath)
            return;

        auto item = std::make_shared<FilesModelItem>();
        item->init = true;
        item->path = file::Path(fileName);
        item->audioPath = media->audioPath;
        item->inOutRange = media->inOutRange;
        item->speed = media->speed;
        item->audioOffset = media->audioOffset;
        item->videoLayer = media->videoLayer;
        item->loop = media->loop;
        item->playback = player->playback();
        item->currentTime = time;
        model->replace(Aindex, item);

        player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        player->setVideoLayer(layer);
        player->setAllAnnotations(annotations);
        ui->uiView->redrawWindows();
    }

    // Versioning
    void first_image_version_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to First Image Version."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        image_version_cb(ui, -1, true);
    }

    void previous_image_version_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Previous Image Version."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        image_version_cb(ui, -1, false);
    }

    void next_image_version_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Next Image Version."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        image_version_cb(ui, 1, false);
    }

    void last_image_version_cb(Fl_Menu_* w, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Go to Last Image Version."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        image_version_cb(ui, 1, true);
    }

    void unlock_features_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Give a donation to support development and unlock features."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifndef __EMSCRIPTEN__
#ifdef _WIN32
        std::string helper = rootpath() + "/bin/license_helper.exe";
#else
        std::string helper = rootpath() + "/bin/license_helper";
#endif
#ifdef __APPLE__
        // This is needed for macOS installed bundle.
        if (!file::isReadable(helper))
        {
            helper = rootpath() + "/../Resources/bin/license_helper";
        }
#endif

        if (!file::isReadable(helper))
        {
            LOG_ERROR(_("Install is broken.  Missing license_helper"));
        }

        int ret = os::exec_command(helper);
        if (ret != 0) return;
#endif
    }

    void help_documentation_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Online documentation."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const std::string& docs = docspath();
        fl_open_uri(docs.c_str());
    }

    void help_tutorials_cb(Fl_Menu_*, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Video Tutorials."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const std::string& tutorials = "https://www.youtube.com/watch?v=8JViz-pPCrg&list=PLxJ9NNBdNfRmd8AQ41AJYmb7WhN99G5C-";
        fl_open_uri(tutorials.c_str());
    }

    void toggle_annotation_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Annotations."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        bool value = ui->uiView->getShowAnnotations();
        ui->uiView->setShowAnnotations(!value);
        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void toggle_sync_send_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Sync Elements."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const Fl_Menu_Item* item = m->mvalue();
        std::string label = item->label();
        if (label == _("Media"))
        {
            ui->uiPrefs->SendMedia->value(item->value());
        }
        else if (label == _("UI"))
        {
            ui->uiPrefs->SendUI->value(item->value());
        }
        else if (label == _("Pan And Zoom"))
        {
            ui->uiPrefs->SendPanAndZoom->value(item->value());
        }
        else if (label == _("Color"))
        {
            ui->uiPrefs->SendColor->value(item->value());
        }
        else if (label == _("Timeline"))
        {
            ui->uiPrefs->SendTimeline->value(item->value());
        }
        else if (label == _("Annotations"))
        {
            ui->uiPrefs->SendAnnotations->value(item->value());
        }
        else if (label == _("Audio"))
        {
            ui->uiPrefs->SendAudio->value(item->value());
        }
        else
        {
            LOG_ERROR("Unknown Sync/Send item " << label);
        }
    }

    void toggle_sync_receive_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Toggle Receive Elements."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const Fl_Menu_Item* item = m->mvalue();
        std::string label = item->label();
        if (label == _("Media"))
        {
            ui->uiPrefs->ReceiveMedia->value(item->value());
        }
        else if (label == _("UI"))
        {
            ui->uiPrefs->ReceiveUI->value(item->value());
        }
        else if (label == _("Pan And Zoom"))
        {
            ui->uiPrefs->ReceivePanAndZoom->value(item->value());
        }
        else if (label == _("Color"))
        {
            ui->uiPrefs->ReceiveColor->value(item->value());
        }
        else if (label == _("Timeline"))
        {
            ui->uiPrefs->ReceiveTimeline->value(item->value());
        }
        else if (label == _("Annotations"))
        {
            ui->uiPrefs->ReceiveAnnotations->value(item->value());
        }
        else if (label == _("Audio"))
        {
            ui->uiPrefs->ReceiveAudio->value(item->value());
        }
        else
        {
            LOG_ERROR("Unknown Sync/Receive item " << label);
        }
    }


    void save_session_as_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Save state of UI and files to "
                                          "a new .mrv2s session file."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const std::string& file = save_session_file();
        if (file.empty())
            return;

        if (save_session_impl(file, ui))
            session::setCurrent(file);
    }

    void save_session_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Save state of UI and files to "
                                          "a .mrv2s session file."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const std::string file = session::current();
        if (file.empty())
            return save_session_as_cb(m, ui);
        else
            save_session_impl(file, ui);
    }

    void load_session_impl(const std::string& fileName, ViewerUI* ui)
    {
        if (session::load(fileName))
        {
            auto settings = ui->app->settings();
            settings->addRecentFile(fileName);
        }

        ui->uiMain->fill_menu(ui->uiMenuBar);
    }

    void load_session_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Load a session file which stores "
                                          "the state of the UI and files."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        const std::string& fileName = open_session_file();
        if (fileName.empty())
            return;

        load_session_impl(fileName, ui);
    }

    void reload_session_cb(Fl_Menu_* m, ViewerUI* ui)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Save and restart a temporary "
                                          "session."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifndef __EMSCRIPTEN__
        std::string fileName = session::current();
        if (fileName.empty())
            fileName = tmppath() + "/temp.mrv2s";

        save_session_impl(fileName, ui);

        int ret = os::execv("", fileName, false);
        if (ret != 0)
        {
            LOG_ERROR(_("Could not restart mrv2 instance with a session file."));
        }
#endif
    }

    void clear_note_annotation_cb(ViewerUI* ui)
    {
        MyViewport* view = ui->uiView;
        if (!view)
            return;
        auto player = view->getTimelinePlayer();
        if (!player)
            return;
        auto annotation = player->getAnnotation();
        if (!annotation)
            return;
        std::shared_ptr< draw::Shape > s;
        auto shapes = annotation->shapes;
        for (auto it = shapes.begin(); it != shapes.end(); ++it)
        {
            if (dynamic_cast< draw::NoteShape* >((*it).get()))
            {
                it = shapes.erase(it);
#ifdef MRV2_NETWORK
                if (ui->uiPrefs->SendAnnotations->value())
                    tcp->pushMessage("Clear Note Annotation", "");
#endif
                break;
            }
        }

        if (shapes.empty())
        {
            player->clearFrameAnnotation();
        }

        if (panel::notesPanel)
            panel::notesPanel->refresh();
    }

    void add_note_annotation_cb(ViewerUI* ui, const std::string& text)
    {
        MyViewport* view = ui->uiView;
        if (!view)
            return;
        auto player = view->getTimelinePlayer();
        if (!player)
            return;
        auto annotation = player->getAnnotation();
        if (!annotation)
        {
            annotation = player->createAnnotation(false);
            if (!annotation)
                return;
        }

        std::shared_ptr< draw::Shape > s;
        for (const auto& shape : annotation->shapes)
        {
            if (dynamic_cast< draw::NoteShape* >(shape.get()))
            {
                s = shape;
                break;
            }
        }
        if (!s)
        {
            s = std::make_shared< draw::NoteShape >();
            annotation->push_back(s);
        }
        auto shape = dynamic_cast< draw::NoteShape* >(s.get());
        if (!shape)
            return;
        shape->text = text;

        if (panel::notesPanel)
            panel::notesPanel->refresh();

#ifdef MRV2_NETWORK
        if (ui->uiPrefs->SendAnnotations->value())
            tcp->pushMessage("Create Note Annotation", text);
#endif
    }

    void edit_text_shape_cb(ViewerUI* ui)
    {
        TextEdit window(400, 190, _("Edit Text Annotation"));

        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        if (ui->uiView->children() > 0 ||
            ui->uiSecondary && ui->uiSecondary->viewport()->children() > 0)
            return;

        auto annotation = player->getAnnotation();
        if (!annotation)
            return;

        for (const auto& shape : annotation->shapes)
        {
#ifdef OPENGL_BACKEND
#ifdef USE_OPENGL2
            if (auto s = dynamic_cast<GL2TextShape*>(shape.get()))
            {
                window.add(s->text);
            }
#endif
            if (auto s = dynamic_cast<GLTextShape*>(shape.get()))
            {
                window.add(s->text);
            }
#endif

#ifdef VULKAN_BACKEND
            if (auto s = dynamic_cast<VKTextShape*>(shape.get()))
            {
                window.add(s->text);
            }
#endif
#ifdef WEBGPU_BACKEND
            if (auto s = dynamic_cast<WGPUTextShape*>(shape.get()))
            {
                window.add(s->text);
            }
#endif
        }
        window.textAnnotations.menu_end();

        if (window.textAnnotations.size() <= 1)
            return;

        window.set_modal();
        window.show();
        while (window.shown())
        {
            Fl::check();
        }
    }

    void clone_file_cb(Fl_Menu_* m, void* d)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            App::ui->uiStatusBar->message(_("Clone the File."));
            return;
        case FL_REASON_LOST_FOCUS:
            App::ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto ui = App::ui;
        auto app = ui->app;
        auto model = app->filesModel();
        if (model->observeFiles()->getSize() < 1)
            return;

        auto item = model->observeA()->get();
        int layer = ui->uiColorChannel->value();

        auto player = ui->uiView->getTimelinePlayer();
        timeline::Playback playback = player->playback();
        auto currentTime = player->currentTime();
        auto inOutRange = player->inOutRange();

        app->open(item->path.get(), item->audioPath.get());

        auto newItem = model->observeA()->get();
        newItem->inOutRange = inOutRange;
        newItem->speed = item->speed;
        newItem->audioOffset = item->audioOffset;
        newItem->loop = item->loop;
        newItem->playback = playback;
        newItem->currentTime = currentTime;
        newItem->annotations = item->annotations;
        newItem->voiceAnnotations = item->voiceAnnotations;

        ui->uiColorChannel->value(layer);
        ui->uiColorChannel->do_callback();

        player = ui->uiView->getTimelinePlayer();
        player->setAllAnnotations(newItem->annotations);
        player->setPlayback(playback);
        player->seek(currentTime);
        panel::redrawThumbnails();
    }

    void refresh_media_cb(Fl_Menu_* m, void* d)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            App::ui->uiStatusBar->message(_("Reload the File."));
            return;
        case FL_REASON_LOST_FOCUS:
            App::ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto app = App::app;
        auto model = app->filesModel();
        auto files = model->observeFiles()->get();
        if (files.size() < 1)
            return;

        ViewerUI* ui = app->ui;
        auto player = ui->uiView->getTimelinePlayer();
        const auto& time = player->currentTime();

        auto origIndex = model->observeAIndex()->get();
        const auto& media = files[origIndex];

        auto item = std::make_shared<FilesModelItem>();
        item->init = true;

        // If a sequence, make sure to reinit it as it
        // may have changed length due to Loading->Gap Frames
        bool isSequence = file::isSequence(media->path);
        if (isSequence)
            item->init = false;

        // Paths
        item->path = media->path;
        item->audioPath = media->audioPath;

        item->audioOffset = media->audioOffset;

        // Layers
        item->videoLayer = media->videoLayer;
        item->videoLayers = media->videoLayers;

        // Playback
        item->timeRange = player->timeRange();
        item->inOutRange = player->inOutRange();
        item->ioInfo = media->ioInfo;
        item->speed = player->speed();
        item->loop = player->loop();
        item->audioOffset = player->audioOffset();
        item->playback = player->playback();
        item->currentTime = time;
        item->mute = media->mute;
        item->volume = media->volume;
        item->timeline.reset();

        // Annotations
        item->annotations = player->getAllAnnotations();
#if !defined(__EMSCRIPTEN__) && defined(TLRENDER_FFMPEG)
        item->voiceAnnotations = player->getAllVoiceAnnotations();
#endif
        // OCIO
        item->ocioIcs = media->ocioIcs;
        item->ocioLook = media->ocioLook;
        item->lutOptions = media->lutOptions;

        int autoPlayback = ui->uiPrefs->AutoPlayback->value();
        ui->uiPrefs->AutoPlayback->value(0);
        model->replace(origIndex, item);

        auto newIndex = model->observeAIndex()->get();
        model->setA(newIndex);

        ui->uiPrefs->AutoPlayback->value(autoPlayback);

        player = ui->uiView->getTimelinePlayer();
        player->resetInPoint();
        player->resetOutPoint();
        player->seek(time);
    }

    void set_stereo_cb(Fl_Menu_* m, void* d)
    {
        auto ui = App::ui;
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Set 3D Stereo image."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto app = ui->app;
        auto model = app->filesModel();
        size_t numFiles = model->observeFiles()->getSize();
        if (numFiles < 1)
            return;

        auto stereoIndex = model->observeStereoIndex()->get();
        if (stereoIndex >= 0)
            return;

        auto Aindex = model->observeAIndex()->get();
        auto Aitem = model->observeA()->get();
        int layerId = Aitem->videoLayer;
        size_t numLayers = ui->uiColorChannel->children();
        if (layerId < 0 || layerId >= numLayers)
            return;

        std::string layer = ui->uiColorChannel->child(layerId)->label();
        std::string matchedLayer = getMatchingLayer(layer, ui);
        if (layer == matchedLayer)
            return;

        size_t i;
        for (i = 0; i < numLayers; ++i)
        {
            layer = ui->uiColorChannel->child(i)->label();
            if (layer == matchedLayer)
                break;
        }

        if (i >= numLayers)
            return;

        clone_file_cb(nullptr, nullptr);

        ui->uiColorChannel->value(i);
        ui->uiColorChannel->do_callback();

        stereoIndex = model->observeAIndex()->get();
        model->setStereo(stereoIndex);

        model->setA(Aindex);

        auto o = model->observeStereo3DOptions()->get();
        o.input = Stereo3DInput::Image;
        model->setStereo3DOptions(o);
    }

    void update_video_frame_cb(Fl_Menu_* m, void* d)
    {
        auto ui = App::ui;
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Update the current frame cache."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        player->updateVideoCache(player->currentTime());
    }

    void refresh_file_cache_cb(Fl_Menu_* m, void* d)
    {
        auto ui = App::ui;
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Refresh the frame cache."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto player = ui->uiView->getTimelinePlayer();
        if (!player)
            return;

        auto context = App::app->getContext();

        // Update the Thumbnail and Playback cache.
        auto thumbnailSystem = context->getSystem<timelineui::ThumbnailSystem>();
        thumbnailSystem->clearCache();

        player->clearCache();
    }

    void refresh_movie_cb(Fl_Menu_* m, void* d)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            App::ui->uiStatusBar->message(_("Refresh the movie."));
            return;
        case FL_REASON_LOST_FOCUS:
            App::ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto app = App::app;
        auto model = app->filesModel();
        if (model->observeFiles()->getSize() < 1)
            return;

        // Check if item is a movie.
        auto item = model->observeA()->get();
        auto path = item->path;
        if (!file::isMovie(path) && !file::isOTIO(path))
            return;

        refresh_file_cache_cb(m, d);
        refresh_media_cb(m, d);
    }

    void copy_filename_cb(Fl_Menu_* m, void* d)
    {
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            App::ui->uiStatusBar->message(_("Copy the Filename to the "
                                          "clipboard."));
            return;
        case FL_REASON_LOST_FOCUS:
            App::ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
        auto app = App::app;
        auto model = app->filesModel();
        if (model->observeFiles()->getSize() < 1)
            return;

        auto item = model->observeA()->get();
        auto path = item->path.get();

        Fl::copy(path.c_str(), path.size(), 1);
    }

    void file_manager_cb(Fl_Menu_* m, void* d)
    {
        auto ui = App::ui;
        switch(Fl::callback_reason())
        {
        case FL_REASON_GOT_FOCUS:
            ui->uiStatusBar->message(_("Bring up the File Manager."));
            return;
        case FL_REASON_LOST_FOCUS:
            ui->uiStatusBar->message("");
            return;
        default:
            break;
        }
#ifndef __EMSCRIPTEN__
        auto app = ui->app;
        auto model = app->filesModel();

        auto item = model->observeA()->get();
        if (!item)
        {
            LOG_ERROR(_("No item selected"));
        }
        auto path = item->path.get();

        file_manager::show_uri(path);
#endif
    }

} // namespace mrv
