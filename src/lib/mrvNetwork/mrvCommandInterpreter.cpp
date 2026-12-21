// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.


#include "mrvNetwork/mrvWebRTCClient.h"
#include "mrvNetwork/mrvCommandInterpreter.h"

#include "mrvFl/mrvOCIO.h"
#include "mrvFLTK/mrvCallbacks.h"
#include "mrvFl/mrvIO.h"
#include "mrvFl/mrvLaserFadeData.h"

#include "mrvPanels/mrvPanelsCallbacks.h"

#include "mrvNetwork/mrvProtocolVersion.h"
#include "mrvNetwork/mrvTCP.h"

#include "mrvOptions/mrvCompareOptions.h"

#include "mrvWidgets/mrViewer.h"

#if defined(OPENGL_BACKEND)
#    include "mrvGL/mrvGLJson.h"
#endif

#if defined(VULKAN_BACKEND)
#    include "mrvVk/mrvVkJson.h"
#endif

#include "mrvCore/mrvFile.h"

#include <tlTimelineUI/IItem.h>

#include <tlDraw/Annotation.h>

#include <tlCore/StringFormat.h>

#include <FL/Fl_Multiline_Input.H>




namespace
{
    const char* kModule = "cmdi";
    const double kTimeout = 0.01;
} // namespace

namespace mrv
{

    void matchRemoteImagePosition(
        const math::Vector2i& remoteViewPos, float remoteZoom,
        const math::Size2i& remoteViewport, const math::Size2i& renderSize,
        const math::Size2i& localViewport, math::Vector2i& localViewPos,
        float& localZoom)
    {
        double aspectW =
            localViewport.w / static_cast<double>(remoteViewport.w);
        double aspectH =
            localViewport.h / static_cast<double>(remoteViewport.h);

        localZoom = remoteZoom * std::min(aspectW, aspectH);

        if (aspectW < aspectH)
        {
            // Scale the remote view position to local viewport
            localViewPos.x = remoteViewPos.x * aspectW;

            double remoteRenderSize = renderSize.h * remoteZoom;
            double localRenderSize = renderSize.h * localZoom;

            localViewPos.y =
                ((remoteViewPos.y * 2 + remoteRenderSize) * aspectH -
                 localRenderSize) /
                2.F;
        }
        else
        {
            // Scale the remote view position to local viewport
            localViewPos.y = remoteViewPos.y * aspectH;

            double remoteRenderSize = renderSize.w * remoteZoom;
            double localRenderSize = renderSize.w * localZoom;

            localViewPos.x =
                ((remoteViewPos.x * 2 + remoteRenderSize) * aspectW -
                 localRenderSize) /
                2.F;
        }
    }

    CommandInterpreter::CommandInterpreter(ViewerUI* gui) :
        ui(gui)
    {
        Fl::add_timeout(kTimeout, (Fl_Timeout_Handler)timerEvent_cb, this);
    }

    CommandInterpreter::~CommandInterpreter()
    {
        Fl::remove_timeout((Fl_Timeout_Handler)timerEvent_cb, this);
    }

    void CommandInterpreter::handlePeerDisconnected(const std::string& peerId)
    {
        if (peerId.empty())
            return; // ot a mesh peer, nothing to clean up
    }

    void CommandInterpreter::parse(const Message& message)
    {
        const std::string& c = message["command"];

        auto app = ui->app;
        auto uiPrefs = ui->uiPrefs;
        auto view = ui->uiView;
        TimelinePlayer* player = nullptr;
        if (view)
            player = view->getTimelinePlayer();

#ifndef NDEBUG
        std::cerr << "Command: " << message << std::endl;
#endif

        try
        {
            using namespace panel;

            tcp->lock();

            // MSVC limits block nesting to 128 levels (error C1061) and
            // every "else if" adds one level, so the dispatch is split in
            // several shorter chains.  Each chain sets handled = false when
            // it does not recognise the command.
            bool handled = true;

            if (c == "sync")
            {
                const std::string peerId = message.value(kLocalPeerIdKey,
                                                         std::string());
                tcp->unlock();
                tcp->syncClient(peerId);
            }
            else if (c == "setPlayback")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }

                timeline::Playback value = message["value"];

                switch (value)
                {
                case timeline::Playback::Forward:
                    play_forwards_cb(nullptr, ui);
                    break;
                case timeline::Playback::Reverse:
                    play_backwards_cb(nullptr, ui);
                    break;
                default:
                case timeline::Playback::Stop:
                    stop_cb(nullptr, ui);
                    break;
                }
            }
            else if (c == "setLoop")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                timeline::Loop value = message["value"];
                player->setLoop(value);
            }
            else if (c == "Open File")
            {
                bool receive = uiPrefs->ReceiveMedia->value();
                if (!receive)
                {
                    tcp->unlock();
                    return;
                }
                const std::string peerId = message.value(kLocalPeerIdKey,
                                                         std::string());
                tl::file::Path remoteFilePath = message["filePath"];
                tl::file::Path remoteAudioFilePath = message["audioFilePath"];

                std::string fileName = remoteFilePath.get();
                std::string audioFileName = remoteAudioFilePath.get();
                replace_path(fileName);
                replace_path(audioFileName);
                if (file::isReadable(fileName) &&
                    (audioFileName.empty() || file::isReadable(audioFileName)))
                {
                    app->open(fileName, audioFileName);
                }
                else if (!peerId.empty())
                {
                    FilesModelItem item;  // dummy item
                    fetchRemoteFile(peerId, remoteFilePath,
                                    remoteAudioFilePath, item);
                }
            }
            else if (c == "closeAll")
            {
                if (uiPrefs->ReceiveMedia->value())
                    close_all_cb(nullptr, ui);
            }
            else if (c == "closeCurrent")
            {
                if (uiPrefs->ReceiveMedia->value())
                    close_current_cb(nullptr, ui);
            }
            else if (c == "Media Items")
            {
                bool receive = uiPrefs->ReceiveMedia->value();
                if (!receive)
                {
                    tcp->unlock();
                    return;
                }
                const std::string peerId = message.value(kLocalPeerIdKey,
                                                         std::string());
                syncMedia(peerId, message);
            }
            else if (c == "Peer Disconnected")
            {
                const std::string peerId = message.value(kLocalPeerIdKey, std::string());
                tcp->unlock();
                handlePeerDisconnected(peerId);
                return;
            }
            else if (c == "seek")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                OTIO_NS::RationalTime value = message["value"];
                player->seek(value);
            }
            else if (c == "Timeline Key Press")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                const int key = message["value"];
                const int modifiers = message["modifiers"];
                ui->uiTimeline->keyPressEvent(key, modifiers);
            }
            else if (c == "Timeline Key Release")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                const int key = message["value"];
                const int modifiers = message["modifiers"];
                ui->uiTimeline->keyReleaseEvent(key, modifiers);
            }
            else if (c == "Timeline Mouse Press")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                const int button = message["button"];
                const bool on = message["on"];
                const int modifiers = message["modifiers"];
                ui->uiTimeline->mousePressEvent(button, on, modifiers);
            }
            else if (c == "Timeline Mouse Move")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                float X = message["X"];
                X *= ui->uiTimeline->pixel_w();
                float Y = message["Y"];
                Y *= ui->uiTimeline->pixel_h();
                ui->uiTimeline->mouseMoveEvent(X, Y);
            }
            else if (c == "Timeline Mouse Release")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                float X = message["X"];
                X *= ui->uiTimeline->pixel_w();
                float Y = message["Y"];
                Y *= ui->uiTimeline->pixel_h();
                int button = message["button"];
                bool on = message["on"];
                int modifiers = message["modifiers"];
                ui->uiTimeline->mouseReleaseEvent(X, Y, button, on, modifiers);
            }
            else if (c == "Timeline Widget Scroll")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                float X = message["X"];
                float Y = message["Y"];
                int modifiers = message["modifiers"];
                ui->uiTimeline->scrollEvent(X, Y, modifiers);
            }
            else if (c == "Timeline Fit")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                ui->uiTimeline->frameView();
            }
            else if (c == "setInOutRange")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                OTIO_NS::TimeRange value = message["value"];
                player->setInOutRange(value);
            }
            else if (c == "setSpeed")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                double value = message["value"];
                player->setSpeed(value);
            }
            else if (c == "setInPoint")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                player->setInPoint();
            }
            else if (c == "resetInPoint")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }

                player->resetInPoint();
            }
            else if (c == "setOutPoint")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }

                player->setOutPoint();
            }
            else if (c == "resetOutPoint")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }

                player->resetOutPoint();
            }
            else if (c == "setVideoLayer")
            {
                bool receive = uiPrefs->ReceiveColor->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                int value = message["value"];
                {
                    ui->uiColorChannel->value(value);
                    ui->uiColorChannel->do_callback();
                }
            }
            else if (c == "Redraw Panel Thumbnails")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive)
                {
                    tcp->unlock();
                    return;
                }
                panel::redrawThumbnails();
            }
            else if (c == "setVolume")
            {
                bool receive = uiPrefs->ReceiveAudio->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                float value = message["value"];

                player->setVolume(value);
                TimelineClass* c = ui->uiTimeWindow;
                c->uiVolume->value(value);
                c->uiVolume->redraw();
            }
            else if (c == "setMute")
            {
                bool receive = uiPrefs->ReceiveAudio->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                bool value = message["value"];

                player->setMute(value);
                TimelineClass* c = ui->uiTimeWindow;
                c->uiAudioTracks->value(value);
                c->uiAudioTracks->do_callback();
            }
            else if (c == "setAudioOffset")
            {
                bool receive = uiPrefs->ReceiveAudio->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }
                double value = message["value"];

                player->setAudioOffset(value);
            }
            else if (c == "start")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }

                player->start();
            }
            else if (c == "end")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }

                player->end();
            }
            else if (c == "framePrev")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }

                player->framePrev();
            }
            else if (c == "frameNext")
            {
                bool receive = uiPrefs->ReceiveTimeline->value();
                if (!receive || !player)
                {
                    tcp->unlock();
                    return;
                }

                player->frameNext();
            }
            else if (c == "undo")
            {
                bool receive = uiPrefs->ReceiveAnnotations->value();
                if (!receive || !view)
                {
                    tcp->unlock();
                    return;
                }
                ui->uiRedoDraw->activate();
                view->undo();
            }
            else if (c == "redo")
            {
                bool receive = uiPrefs->ReceiveAnnotations->value();
                if (!receive || !view)
                {
                    tcp->unlock();
                    return;
                }
                ui->uiUndoDraw->activate();
                view->redo();
            }
            else
            {
                handled = false;
            }

            if (!handled)
            {
                handled = true;
                if (c == "setEnvironmentMapOptions")
                {
                    bool receive = uiPrefs->ReceivePanAndZoom->value();
                    if (!receive || !view)
                    {
                        tcp->unlock();
                        return;
                    }
                    const EnvironmentMapOptions& o = message["value"];
                    view->setEnvironmentMapOptions(o);
                }
                else if (c == "setOCIOOptions")
                {
                    bool receive = uiPrefs->ReceiveColor->value();
                    if (!receive || !view)
                    {
                        tcp->unlock();
                        return;
                    }
                    const tl::timeline::OCIOOptions& local = view->getOCIOOptions();
                    tl::timeline::OCIOOptions o = message["value"];

                    // If we cannot read the config file, keep the local one
                    replace_path(o.fileName);
                    if (o.fileName.empty() || !file::isReadable(o.fileName))
                    {
                        o.fileName = local.fileName;
                        if (o.fileName.empty() || !file::isReadable(o.fileName))
                        {
                            o.fileName = uiPrefs->OCIOConfig->value();
                        }
                    }

                    int index = ocio::icsIndex(o.input);
                    ui->uiICS->value(index);

                    std::string mergedView =
                        ocio::combineView(o.display, o.view);
                    index = ocio::viewIndex(mergedView);
                    ui->uiOCIOView->value(index);

                    index = ocio::lookIndex(o.look);
                    ui->uiOCIOLook->value(index);

                    view->setOCIOOptions(o);
                }
                else if (c == "Display Options")
                {
                    bool receive = uiPrefs->ReceiveColor->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    const tl::timeline::DisplayOptions& o = message["value"];
                    app->setDisplayOptions(o);
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                }
                else if (c == "setBackgroundOptions")
                {
                    const tl::timeline::BackgroundOptions& o = message["value"];
                    view->setBackgroundOptions(o);
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                }
                else if (c == "setCompareOptions")
                {
                    const tl::timeline::CompareOptions& o = message["value"];
                    app->filesModel()->setCompareOptions(o);
                }
                else if (c == "setStereo3DOptions")
                {
                    const Stereo3DOptions& o = message["value"];
                    app->filesModel()->setStereo3DOptions(o);
                }
                else if (c == "Set A Index")
                {
                    int value = message["value"];
                    app->filesModel()->setA(value);
                }
                else if (c == "Set B Indexes")
                {
                    std::vector<int> values = message["value"];
                    app->filesModel()->clearB();
                    for (auto value : values)
                    {
                        app->filesModel()->setB(value, true);
                    }
                }
                else if (c == "Set Stereo Index")
                {
                    int value = message["value"];
                    app->filesModel()->setStereo(value);
                }
                else if (c == "Image Options")
                {
                    bool receive = uiPrefs->ReceiveColor->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    const tl::timeline::ImageOptions& o = message["value"];
                    app->setImageOptions(o);
                }
                else if (c == "LUT Options")
                {
                    bool receive = uiPrefs->ReceiveColor->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    const tl::timeline::LUTOptions& o = message["value"];
                    app->setLUTOptions(o);
                }
                else if (c == "gain")
                {
                    bool receive = uiPrefs->ReceiveColor->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    float value = message["value"];
                    ui->uiGain->value(value);
                    ui->uiGain->do_callback();
                }
                else if (c == "gamma")
                {
                    bool receive = uiPrefs->ReceiveColor->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    float value = message["value"];
                    ui->uiGamma->value(value);
                    ui->uiGamma->do_callback();
                }
                else if (c == "saturation")
                {
                    bool receive = uiPrefs->ReceiveColor->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    float value = message["value"];
                    ui->uiSaturation->value(value);
                    ui->uiSaturation->do_callback();
                }
                else if (c == "Clear Note Annotation")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    clear_note_annotation_cb(ui);
                    if (annotationsPanel)
                    {
                        annotationsPanel->notes->value("");
                    }
                }
                else if (c == "Create Note Annotation")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    const std::string& text = message["value"];
                    add_note_annotation_cb(ui, text);
                    if (annotationsPanel)
                    {
                        annotationsPanel->notes->value(text.c_str());
                    }
                }
                else if (c == "Create Shape")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto annotation = player->getAnnotation();
                    if (!annotation)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto shape = messageToShape(message["value"]);
                    annotation->shapes.push_back(shape);

                    // Create annotation menus if not there already
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                    view->updateUndoRedoButtons();
                    view->redrawWindows();
                }
                else if (c == "Remove Shape")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto annotation = player->getAnnotation();
                    if (!annotation)
                    {
                        tcp->unlock();
                        return;
                    }

                    int index = message["value"];
                    if (index >= 0 && index < annotation->shapes.size())
                    {
                        auto shape = annotation->shapes[index];
                        annotation->remove(shape);
                        view->redrawWindows();
                        ui->uiTimeline->redraw();
                    }
                }
                else if (c == "Modify Shape")
                {
                    // A shape was moved or rescaled.  Replace it and record
                    // the change in the undo queue like the sender did.
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto annotation = player->getAnnotation();
                    if (!annotation)
                    {
                        tcp->unlock();
                        return;
                    }

                    const int index = message["value"]["index"];
                    if (index >= 0 && index < annotation->shapes.size())
                    {
                        auto before = annotation->shapes[index];
                        auto shape = messageToShape(message["value"]["shape"]);
                        annotation->shapes[index] = shape;
                        // Not player->commitShapeEdit(): that would send the
                        // message back to the sender.
                        annotation->commitModify(shape, before);
                        view->updateUndoRedoButtons();
                        view->redrawWindows();
                        ui->uiTimeline->redraw();
                    }
                }
                else if (c == "Delete Shape")
                {
                    // Undoable deletion (Delete key on a selected shape).
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto annotation = player->getAnnotation();
                    if (!annotation)
                    {
                        tcp->unlock();
                        return;
                    }

                    const int index = message["value"];
                    if (index >= 0 && index < annotation->shapes.size())
                    {
                        auto shape = annotation->shapes[index];
                        if (player->removeShape(annotation, shape))
                        {
                            view->redrawWindows();
                            ui->uiTimeline->redraw();
                            view->updateUndoRedoButtons();
                        }
                    }
                }
                else if (c == "Timeline/Set Selected Items")
                {
                    bool receive = uiPrefs->ReceiveTimeline->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }

                    std::vector<tl::timeline::MoveData> value =
                        message["value"];
                    ui->uiTimeline->setSelectedItems(value);
                }
                else if (c == "Timeline/Set Selected Transitions")
                {
                    bool receive = uiPrefs->ReceiveTimeline->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }

                    std::vector<tl::timeline::MoveData> value =
                        message["value"];
                    ui->uiTimeline->setSelectedTransitions(value);
                }
                else if (c == "Laser Fade")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto annotation = player->getAnnotation();
                    if (!annotation)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto shape = annotation->lastShape();
                    if (!shape)
                    {
                        tcp->unlock();
                        return;
                    }

                    // Start laser fading
                    LaserFadeData* laserData = new LaserFadeData;
                    laserData->view = view;
                    laserData->annotation = annotation;
                    laserData->shape = shape;

                    Fl::add_timeout(
                        0.0, (Fl_Timeout_Handler)MyViewport::laserFade_cb,
                        laserData);

                    // Create annotation menus if not there already
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                    view->redrawWindows();
                }
                else if (c == "Add Shape Point")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto annotation = player->getAnnotation();
                    if (!annotation)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto lastShape = annotation->lastShape();
                    if (!lastShape)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto shape = dynamic_cast< draw::PathShape* >(lastShape.get());
                    if (!shape)
                    {
                        tcp->unlock();
                        return;
                    }

                    draw::Point value = message["value"];

#ifdef OPENGL_BACKEND
                    math::Size2i size = App::ui->uiView->getRenderSize();
                    value.y = size.h - value.y;
#endif
                    shape->pts.push_back(value);
                    view->redrawWindows();
                }
                else if (c == "Update Shape")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto annotation = player->getAnnotation();
                    if (!annotation)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto shape = messageToShape(message["value"]);
                    annotation->shapes.pop_back();
                    annotation->shapes.push_back(shape);
                    view->updateUndoRedoButtons();
                    view->redrawWindows();
                }
                else if (c == "End Shape")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto annotation = player->getAnnotation();
                    if (!annotation)
                    {
                        tcp->unlock();
                        return;
                    }
                    auto shape = messageToShape(message["value"]);
                    annotation->shapes.push_back(shape);

                    // Create annotation menus if not there already
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                    view->updateUndoRedoButtons();
                    view->redrawWindows();
                }
                else if (c == "updateVideoCache")
                {
                    if (!player)
                    {
                        tcp->unlock();
                        return;
                    }
                    const OTIO_NS::RationalTime& time = message["value"];
                    player->updateVideoCache(time);
                }
                else if (c == "clearCache")
                {
                    if (!player)
                    {
                        tcp->unlock();
                        return;
                    }
                    player->clearCache();
                }
                else if (c == "Create Annotation")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool allFrames = message["value"];
                    player->createAnnotation(allFrames);
                }
                else if (c == "Annotations")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive || !player)
                    {
                        tcp->unlock();
                        return;
                    }

                    const std::vector<draw::Annotation>& tmp = message["value"];

                    std::vector< std::shared_ptr<draw::Annotation> > annotations;
                    for (const auto& ann : tmp)
                    {
                        std::shared_ptr< draw::Annotation > annotation =
                            messageToAnnotation(ann);
                        annotations.push_back(annotation);
                    }
                    player->mergeAllAnnotations(annotations);

                    ui->uiTimeline->redraw();
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                }
                else if (c == "viewPosAndZoom")
                {
                    bool receive = uiPrefs->ReceivePanAndZoom->value();
                    if (!receive || !view)
                    {
                        tcp->unlock();
                        return;
                    }

                    float remoteZoom = message["zoom"];

                    // When all files are closed, we get an infinite zoom (null),
                    if (isinf(remoteZoom))
                    {
                        tcp->unlock();
                        return;
                    }

                    const math::Vector2i& remoteViewPos = message["viewPos"];
                    const auto& remoteViewport = message["viewport"];
                    const auto viewport = view->getViewportSize();
                    const auto renderSize = view->getRenderSize();

                    // Output values
                    math::Vector2i localViewPos; // Local view position (panning)
                    float localZoom;             // Local zoom factor

                    // Call the function to match the remote image position
                    matchRemoteImagePosition(
                        remoteViewPos, remoteZoom, remoteViewport, renderSize,
                        viewport, localViewPos, localZoom);

                    view->setViewPosAndZoom(localViewPos, localZoom);
                }
                else if (c == "Show Annotations")
                {
                    bool receive = uiPrefs->ReceiveAnnotations->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    view->setShowAnnotations(value);
                }
                else
                {
                    handled = false;
                }
            }

            if (!handled)
            {
                handled = true;
                if (c == "Menu Bar")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if (value)
                    {
                        ui->uiMenuBar->show();
                    }
                    else
                    {
                        ui->uiMenuBar->hide();
                    }
                    ui->uiRegion->layout();
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                }
                else if (c == "Top Bar")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if (value)
                    {
                        ui->uiTopBar->show();
                    }
                    else
                    {
                        ui->uiTopBar->hide();
                    }
                    ui->uiRegion->layout();
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                }
                else if (c == "Pixel Bar")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if (value)
                    {
                        ui->uiPixelBar->show();
                    }
                    else
                    {
                        ui->uiPixelBar->hide();
                    }
                    ui->uiRegion->layout();
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                }
                else if (c == "Bottom Bar")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if (value)
                    {
                        ui->uiBottomBar->show();
                    }
                    else
                    {
                        ui->uiBottomBar->hide();
                    }
                    ui->uiRegion->layout();
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                }
                else if (c == "Status Bar")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if (value)
                    {
                        ui->uiStatusBar->show();
                    }
                    else
                    {
                        ui->uiStatusBar->hide();
                    }
                    ui->uiRegion->layout();
                }
                else if (c == "Action Bar")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if (value)
                    {
                        ui->uiToolsGroup->show();
                    }
                    else
                    {
                        ui->uiToolsGroup->hide();
                    }
                    ui->uiViewGroup->layout();
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                }
                else if (c == "Fullscreen")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive || !view)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    view->setFullScreenMode(value);
                }
                else if (c == "Presentation")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive || !view)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    view->setPresentationMode(value);
                }
                else if (c == "Selection Area")
                {
                    bool receive = uiPrefs->ReceiveColor->value();
                    if (!receive || !view)
                    {
                        tcp->unlock();
                        return;
                    }
                    const math::Box2i& area = message["value"];
                    view->setSelectionArea(area);
                }
                else if (c == "One Panel Only")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && panel::onlyOne()) ||
                        (value && !panel::onlyOne()))
                        toggle_one_panel_only_cb(nullptr, ui);
                }
                else if (c == "Color Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && colorPanel) || (value && !colorPanel))
                        color_panel_cb(nullptr, ui);
                }
                else if (c == "Annotations Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && annotationsPanel) ||
                        (value && !annotationsPanel))
                        annotations_panel_cb(nullptr, ui);
                }
                else if (c == "Background Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && backgroundPanel) || (value && !backgroundPanel))
                        background_panel_cb(nullptr, ui);
                }
                else if (c == "Color Area Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && colorAreaPanel) || (value && !colorAreaPanel))
                        color_area_panel_cb(nullptr, ui);
                }
                else if (c == "Compare Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && comparePanel) || (value && !comparePanel))
                        compare_panel_cb(nullptr, ui);
                }
                else if (c == "Environment Map Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && environmentMapPanel) ||
                        (value && !environmentMapPanel))
                        environment_map_panel_cb(nullptr, ui);
                }
                else if (c == "Files Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && filesPanel) || (value && !filesPanel))
                        files_panel_cb(nullptr, ui);
                }
                else if (c == "Histogram Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && histogramPanel) || (value && !histogramPanel))
                        histogram_panel_cb(nullptr, ui);
                }
                else if (c == "Media Info Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && imageInfoPanel) || (value && !imageInfoPanel))
                        image_info_panel_cb(nullptr, ui);
                }
                else if (c == "Editing")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    EditMode value = message["value"];
                    editMode = value;
                    editModeH = message["height"];
                    editModeH *= ui->uiView->pixels_per_unit();
                    bool presentation = ui->uiView->getPresentationMode();
                    if (!presentation)
                        ui->uiView->resizeWindow();

                    set_edit_mode_cb(value, ui);
                }
                else if (c == "WebRTC Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && webrtcPanel) || (value && !webrtcPanel))
                        webrtc_panel_cb(nullptr, ui);
                }
                else if (c == "USD Panel")
                {
#ifdef TLRENDER_USD
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && usdPanel) || (value && !usdPanel))
                        usd_panel_cb(nullptr, ui);
#endif
                }
                else if (c == "NDI Panel")
                {
#ifdef TLRENDER_NDI
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && ndiPanel) || (value && !ndiPanel))
                        ndi_panel_cb(nullptr, ui);
#endif
                }
                // Logs panel is not sent nor received.
                else if (c == "Python Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
#ifdef MRV2_PYBIND11
                    bool value = message["value"];
                    if ((!value && pythonPanel) || (value && !pythonPanel))
                        python_panel_cb(nullptr, ui);
#endif
                }
                else if (c == "Settings Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && settingsPanel) || (value && !settingsPanel))
                        settings_panel_cb(nullptr, ui);
                }
                else if (c == "Vectorscope Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && vectorscopePanel) ||
                        (value && !vectorscopePanel))
                        vectorscope_panel_cb(nullptr, ui);
                }
                else if (c == "Waveform Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && waveformPanel) ||
                        (value && !waveformPanel))
                        waveform_panel_cb(nullptr, ui);
                }
                else if (c == "Stereo 3D Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && stereo3DPanel) || (value && !stereo3DPanel))
                        stereo3D_panel_cb(nullptr, ui);
                }
                else if (c == "Stats Panel")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    if ((!value && statsPanel) || (value && !statsPanel))
                        stats_panel_cb(nullptr, ui);
                }
                else
                {
                    handled = false;
                }
            }

            if (!handled)
            {
                handled = true;
                if (c == "setTimelineDisplayOptions")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    timelineui::DisplayOptions value = message["value"];
                    ui->uiTimeline->setDisplayOptions(value);
                }
                else if (c == "Edit/Tracks/Add Video Track Above")
                {
                    bool receive = uiPrefs->ReceiveTimeline->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    edit_add_video_track_above_cb(nullptr, ui);
                }
                else if (c == "Edit/Tracks/Add Audio Track Above")
                {
                    bool receive = uiPrefs->ReceiveTimeline->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    edit_add_audio_track_above_cb(nullptr, ui);
                }
                else if (c == "Edit/Tracks/Add Video Track Below")
                {
                    bool receive = uiPrefs->ReceiveTimeline->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    edit_add_video_track_below_cb(nullptr, ui);
                }
                else if (c == "Edit/Tracks/Add Audio Track Below")
                {
                    bool receive = uiPrefs->ReceiveTimeline->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    edit_add_audio_track_below_cb(nullptr, ui);
                }
                else if (c == "Timeline/FrameView")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    ui->uiTimeline->frameView();
                }
                else if (c == "Timeline/ScrollToCurrentFrame")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    ui->uiTimeline->setScrollToCurrentFrame(value);
                }
                else if (c == "setTimelineEditable")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    bool value = message["value"];
                    ui->uiTimeline->setEditable(value);
                }
                else if (c == "Clear Frame Annotations")
                {
                    annotation_clear_cb(nullptr, ui);
                }
                else if (c == "Clear All Annotations")
                {
                    annotation_clear_all_cb(nullptr, ui);
                }
                else if (c == "Add Clip to Timeline")
                {
                    int Aindex = message["value"];
                    add_clip_to_timeline_cb(Aindex, ui);
                }
                else if (c == "Edit/Frame/Cut")
                {
                    edit_frame_cut_cb(nullptr, ui);
                }
                else if (c == "Edit/Frame/Copy")
                {
                    edit_frame_copy_cb(nullptr, ui);
                }
                else if (c == "Edit/Frame/Paste")
                {
                    edit_frame_paste_cb(nullptr, ui);
                }
                else if (c == "Edit/Frame/Insert")
                {
                    edit_frame_insert_cb(nullptr, ui);
                }
                else if (c == "Edit/Time/Slice") // OK
                {
                    OTIO_NS::RationalTime time = message["value"];
                    auto player = ui->uiView->getTimelinePlayer();
                    player->seek(time);
                    edit_time_slice_clip_cb(nullptr, ui);
                }
                else if (c == "Edit/Time/Remove") // OK
                {
                    edit_time_remove_clip_cb(nullptr, ui);
                }
                else if (c == "Edit/Time/Audio Clip/Insert") // OK
                {
                    std::string audioFile = message["value"];
                    edit_time_insert_audio_clip(ui, audioFile);
                }
                else if (c == "Edit/Time/Audio Gap/Insert") // OK
                {
                    edit_time_insert_audio_gap_cb(nullptr, ui);
                }
                else if (c == "Edit/Time/Audio Clip/Remove") // OK
                {
                    edit_time_remove_audio_clip_cb(nullptr, ui);
                }
                else if (c == "Edit/Time/Audio Gap/Remove")  // OK
                {
                    edit_time_remove_audio_gap_cb(nullptr, ui);
                }
                else if (c == "Edit/Time/Video Gap/Insert") // OK
                {
                    edit_time_insert_video_gap_cb(nullptr, ui);
                }
                else if (c == "Edit/Time/Video Gap/Remove") // OK
                {
                    edit_time_remove_video_gap_cb(nullptr, ui);
                }
                else if (c == "Edit/Selected/Remove")
                {
                    edit_selected_remove_cb(nullptr, ui);
                }
                else if (c == "Edit/Selected/Add Transition")
                {
                    edit_selected_add_transition_cb(nullptr, ui);
                }
                else if (c == "Edit/Undo")
                {
                    edit_undo_cb(nullptr, ui);
                }
                else if (c == "Edit/Redo")
                {
                    edit_redo_cb(nullptr, ui);
                }
                else if (c == "setEditMode")
                {
                    timeline::EditMode editMode = message["value"];
                    ui->uiView->setEditMode(editMode);
                }
                else if (c == "setFilesPanelOptions")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }

                    const FilesPanelOptions& o = message["value"];
                    app->filesModel()->setFilesPanelOptions(o);
                }
                else if (c == "setMediaReferenceKey")
                {
                    bool receive = uiPrefs->ReceiveUI->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    std::string key = message["value"];

                    player->setMediaReferenceKey(key);
                    player->clearCache();
                    ui->uiTimeline->setTimelinePlayer(nullptr);
                    ui->uiTimeline->setTimelinePlayer(player);
                    ui->uiView->redrawWindows();
                }
                else if (c == "EditMove")
                {
                    bool receive = uiPrefs->ReceiveTimeline->value();
                    if (!receive)
                    {
                        tcp->unlock();
                        return;
                    }
                    const std::vector<timeline::MoveData> moves =
                        message["value"];
                    edit_move_clip_annotations(moves, ui);
                }
                else if (c == "Protocol Version")
                {
                    int value = message["value"];
                    if (value != kProtocolVersion)
                    {
                        /* xgettext:c++-format */
                        const std::string msg =
                            tl::string::Format(
                                _("Server protocol version is {0}.  Client "
                                  "protocol version is {1}"))
                                .arg(value)
                                .arg(kProtocolVersion);
                        LOG_ERROR(msg);
                    }
                }
                else
                {
                    handled = false;
                }
            }

            if (!handled)
            {
                // @todo: Unknown command
                std::string err =
                    tl::string::Format("Ignored network command {0}.").arg(c);
                LOG_ERROR(err);
            }
        }
        catch (const std::exception& e)
        {
            LOG_ERROR(e.what() << " message=" << message);
        }
        tcp->unlock();
    }

    void CommandInterpreter::timerEvent()
    {

        if (!tcp)
        {
            Fl::repeat_timeout(
                kTimeout, (Fl_Timeout_Handler)timerEvent_cb, this);
            return;
        }

        while (tcp->hasReceive())
        {
            const Message message = tcp->popMessage();
            parse(message);
        }
        Fl::repeat_timeout(kTimeout, (Fl_Timeout_Handler)timerEvent_cb, this);
    }

    void CommandInterpreter::timerEvent_cb(void* arg)
    {
        CommandInterpreter* c = static_cast< CommandInterpreter* >(arg);
        c->timerEvent();
    }
} // namespace mrv
