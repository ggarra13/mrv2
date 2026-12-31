// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include "mrvOptions/mrvEnums.h"

#include "mrvCore/mrvBackend.h"

#include "mrvPanelWidget.h"

#ifdef TLRENDER_OCIO
#    include <tlTimelineUI/OCIOSDR.h>
#endif

#include <tlTimelineUI/ThumbnailSystem.h>

#include <tlCore/Time.h>
#include <tlCore/Path.h>

#include <map>

class ViewerUI;
class Fl_Widget;

namespace tl
{
    namespace timeline
    {
        class Timeline;
    }
}

namespace mrv
{
    class ThumbnailCreator;
    class FilesModelItem;

    namespace panel
    {
        using namespace tl;
        class ThumbnailPanel : public PanelWidget
        {
        public:
            ThumbnailPanel(ViewerUI* ui);
            virtual ~ThumbnailPanel();

            //! FLTK callbacks
            static void timerEvent_cb(ThumbnailPanel* data);
            void timerEvent();

            void clearCache();


        protected:

            void _createThumbnail(
                Fl_Widget* widget,
                const std::shared_ptr<FilesModelItem>&,
                const OTIO_NS::RationalTime& time, const int layerId = 0,
                const std::string& mediaReferenceKey = "");

            void _createThumbnail(
                Fl_Widget* widget,
                const std::shared_ptr<FilesModelItem>&,
                const file::Path& path,
                const std::shared_ptr<timeline::Timeline>& timeline,
                const OTIO_NS::RationalTime& time, const int layerId = 0,
                const std::string& mediaReferenceKey = "");

            void _cancelRequests();

            //! Default Thumbnail Size.
            image::Size size = image::Size(128, 64);

        protected:
            //! Whether to clear the cache for the thumbnails.
            bool _clearCache = false;
#ifdef TLRENDER_OCIO
            std::map<Fl_Widget*, timelineui::OCIOCPUProcessor > _ocioProcessors;
#endif
            std::map<Fl_Widget*, bool > _ocioSDR;
            std::map<Fl_Widget*, timelineui::ThumbnailRequest> thumbnailRequests;
        };

    } // namespace panel
} // namespace mrv
