// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2023 Darby Johnston
// All rights reserved.

#include "mrvWidgets/mrViewer.h"

#include "mrvPanels/mrvThumbnailPanel.h"

#include "mrvIcons/NDI.h"

#include "mrvCore/mrvFile.h"
#include "mrvFLTK/mrvWait.h"

#include <tlTimeline/Timeline.h>
#ifdef TLRENDER_OCIO
#    include <tlTimelineUI/OCIOSDR.h>
#endif

#include <tlCore/StringFormat.h>

#include <FL/Fl_Widget.H>
#include <FL/Fl.H>

#ifdef MRV2_PYBIND11
#    include <pybind11/embed.h>
namespace py = pybind11;
#endif

#include <random>

namespace
{
    const float kTimeout = 0.01;
}

namespace mrv
{

    namespace panel
    {

        ThumbnailPanel::ThumbnailPanel(ViewerUI* ui) :
            PanelWidget(ui)
        {
            Fl::add_timeout(kTimeout, (Fl_Timeout_Handler)timerEvent_cb, this);
        }

        ThumbnailPanel::~ThumbnailPanel()
        {
            _cancelRequests();
            Fl::remove_timeout((Fl_Timeout_Handler)timerEvent_cb, this);
        }

        void ThumbnailPanel::timerEvent_cb(ThumbnailPanel* panel)
        {
            panel->timerEvent();
        }

        void ThumbnailPanel::timerEvent()
        {
            auto i = thumbnailRequests.begin();
            while (i != thumbnailRequests.end())
            {
                if (i->second.future.valid() &&
                    i->second.future.wait_for(std::chrono::seconds(0)) ==
                        std::future_status::ready)
                {
                    if (auto image = i->second.future.get())
                    {
                        if (image::PixelType::RGBA_U8 == image->getPixelType())
                        {
                            const int w = image->getWidth();
                            const int h = image->getHeight();
                            const int depth = 4;

                            uint8_t* pixelData = new uint8_t[w * h * depth];

                            auto rgbImage =
                                new Fl_RGB_Image(pixelData, w, h, depth);
                            rgbImage->alloc_array = true;
                            uint8_t* d = pixelData;
                            const uint8_t* s = image->getData();
                            if (s)
                            {

#ifdef OPENGL_BACKEND
                                for (int y = 0; y < h; ++y)
                                {
                                    std::memcpy(
                                        d + (h - 1 - y) * w * 4, s + y * w * 4,
                                        w * 4);
                                }
#endif

#if defined(VULKAN_BACKEND) || defined(WEBGPU_BACKEND)
                                std::memcpy(d, s, w * h * depth);
#endif
                            }
                            else
                            {
                                std::memset(d, 255, w * h * depth);
                            }

#ifdef TLRENDER_OCIO
                            // Apply OCIO (always SDR, FLTK is an sRGB
                            // surface) on the CPU.
                            auto j = _ocioProcessors.find(i->first);
                            if (j != _ocioProcessors.end())
                            {
                                j->second.apply(pixelData, w, h);
                            }
#endif

                            i->first->bind_image(rgbImage);
                            i->first->redraw();
                        }
                    }
                    i = thumbnailRequests.erase(i);
                }
                else
                {
                    ++i;
                }
            }
            Fl::repeat_timeout(
                kTimeout, (Fl_Timeout_Handler)timerEvent_cb, this);
        }

        void ThumbnailPanel::_createThumbnail(
            Fl_Widget* widget, const std::shared_ptr<FilesModelItem>& item,
            const OTIO_NS::RationalTime& time, const int layerId,
            const std::string& mediaReferenceKey)
        {
            static Fl_SVG_Image* NDIimage = MRV2_LOAD_SVG(NDI);

            if (file::isTemporaryNDI(item->path))
            {
                widget->bind_image(NDIimage->copy());
                return;
            }

            if (item->timeline)
            {
                _createThumbnail(widget, item, item->path, item->timeline,
                                 time, layerId, mediaReferenceKey);
            }
            else
            {
                // Needed as path is changed by Timeline class
                file::Path path(item->path);

                const auto context = App::app->getContext();
                const auto timeline = timeline::Timeline::create(context, path);
                item->timeline = timeline;
                _clearCache = true;

                _createThumbnail(widget, item, path, timeline, time, layerId,
                                 mediaReferenceKey);
            }
        }

        void ThumbnailPanel::_createThumbnail(
            Fl_Widget* widget,
            const std::shared_ptr<FilesModelItem>& item,
            const file::Path& path,
            const std::shared_ptr<timeline::Timeline>& timeline,
            const OTIO_NS::RationalTime& currentTime, const int layerId,
            const std::string& mediaReferenceKey)
        {
            TLRENDER_P();

            try
            {

#ifdef TLRENDER_OCIO
                // Same OCIO as the viewport; HDR display / views are
                // converted to SDR inside the processor.
                if (!file::isMovie(path) && !file::isOTIO(path) &&
                    !file::isOTIOZ(path))
                {
                    _ocioProcessors[widget] = timelineui::OCIOCPUProcessor();
                    auto ocio = p.ui->uiView->getOCIOOptions();
                    ocio.input = item->ocioIcs;
                    if (ocio.input.empty())
                        ocio.input = OCIO::ROLE_SCENE_LINEAR;
                    _ocioProcessors[widget].setOptions(ocio);
                }
#endif

                const auto context = App::app->getContext();
                auto thumbnailSystem =
                    context->getSystem<timelineui::ThumbnailSystem>();

#ifdef MRV2_PYBIND11
                // Only release the GIL if this thread currently holds it
                std::unique_ptr<py::gil_scoped_release> release;
                if (PyGILState_Check())
                {
                    release = std::make_unique<py::gil_scoped_release>();
                }
#endif
                const auto& timeRange = timeline->getTimeRange();

                auto time = currentTime;

                if (file::isMovie(path))
                {
                    double start = p.ui->uiPrefs->uiStartTimeOffset->value();
                    time -= OTIO_NS::RationalTime(start, currentTime.rate());
                }

                if (time::isValid(timeRange))
                {
                    auto startTime = timeRange.start_time();
                    auto endTime = timeRange.end_time_inclusive();

                    if (time < startTime)
                        time = startTime;
                    else if (time > endTime)
                        time = endTime;
                }

                auto it = thumbnailRequests.find(widget);
                if (it != thumbnailRequests.end())
                {
                    const auto& request = it->second;
                    thumbnailSystem->cancelRequests({request.id});
                    thumbnailRequests.erase(it);
                }

                io::Options options;
                if (_clearCache)
                {
                    std::random_device rd;
                    options["ClearCache"] = string::Format("{0}").arg(rd());
                }

                options["Layer"] = string::Format("{0}").arg(layerId);

                std::optional<OTIO_NS::RationalTime> optTime;
                if (time::isValid(time))
                    optTime = time;

                thumbnailRequests[widget] =
                    thumbnailSystem->getThumbnail(path, size.h, optTime,
                                                  mediaReferenceKey, options);
            }
            catch (const std::exception& e)
            {
                // We don't log errors on purpose
            }
        }

        void ThumbnailPanel::clearCache()
        {
            _clearCache = true;
        }

        void ThumbnailPanel::_cancelRequests()
        {
            const auto context = App::app->getContext();
            auto thumbnailSystem = context->getSystem<timelineui::ThumbnailSystem>();
            std::vector<uint64_t> ids;
            for (const auto& i : thumbnailRequests)
            {
                const auto& request = i.second;
                ids.push_back(request.id);
            }
            thumbnailSystem->cancelRequests(ids);
            thumbnailRequests.clear();
        }

    } // namespace panel

} // namespace mrv
