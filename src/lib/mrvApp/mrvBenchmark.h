// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.
//
// Based on the DJV benchmark, Copyright Contributors to the DJV project.

#pragma once

#include <tlTimeline/Player.h>

#include <tlCore/Context.h>
#include <tlCore/Util.h>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

class ViewerUI;

namespace mrv
{
    using namespace tl;

    //! Playback measurement.
    //!
    //! Plays for a while, reports the frame rate that reached the viewport and
    //! the frames dropped, then exits. It measures whether playback keeps up,
    //! not what drawing costs.
    //!
    //! The window stays on screen, as FLTK does not draw hidden
    //! windows. Keep it visible and uncovered during the run. Vsync is turned
    //! off, though the platform or driver may still enforce it.
    class Benchmark
    {
        TLRENDER_NON_COPYABLE(Benchmark);

    public:
        Benchmark(const std::shared_ptr<system::Context>&, ViewerUI*,
                  double seconds);

        ~Benchmark();

        //! Start playback and arm the sampling timer. Returns false if there
        //! is nothing to play. After this returns true, run the event loop.
        bool begin(timeline::Playback);

        //! Whether the run produced a measurement.
        bool succeeded() const;

    private:
        static void _tick_cb(void*);
        void _tick();
        void _note(const std::string&);
        void _report();

        std::shared_ptr<system::Context> _context;
        ViewerUI* _ui = nullptr;
        double _seconds = 0.0;

        std::chrono::steady_clock::time_point _startTime;
        bool _warm = false;
        std::vector<double> _fps;
        uint64_t _droppedStart = 0;
        bool _success = false;
    };
} // namespace mrv
