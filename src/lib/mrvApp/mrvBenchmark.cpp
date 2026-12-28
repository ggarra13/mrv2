// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.
//
// Based on the DJV benchmark, Copyright Contributors to the DJV project.

#include "mrvApp/mrvBenchmark.h"

#include "mrvFl/mrvTimelinePlayer.h"
#include "mrvFLTK/mrvCallbacks.h"
#include "mrvWidgets/mrViewer.h"

#include <FL/Fl.H>

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <numeric>

namespace mrv
{
    namespace
    {
        const double kTickInterval = 0.1;

        // Samples taken while the cache fills are thrown away.
        const double kWarmupSeconds = 1.0;
    } // namespace

    Benchmark::Benchmark(
        const std::shared_ptr<system::Context>& context, ViewerUI* ui,
        double seconds) :
        _context(context),
        _ui(ui),
        _seconds(seconds)
    {
    }

    Benchmark::~Benchmark()
    {
        Fl::remove_timeout(_tick_cb, this);
    }

    bool Benchmark::begin(timeline::Playback playback)
    {
        auto player = _ui->uiView->getTimelinePlayer();
        if (!player)
        {
            _note("no file to play");
            return false;
        }

        // The viewport only counts frames while drawing the FPS HUD.
        _ui->uiView->setHudDisplay(static_cast<HudDisplay>(
            static_cast<int>(_ui->uiView->getHudDisplay()) |
            static_cast<int>(HudDisplay::kFPS)));
        _ui->uiView->setHudActive(true);

        _ui->uiView->swap_interval(0);
        _ui->uiTimeline->swap_interval(0);

        player->setPlayback(playback);
        _startTime = std::chrono::steady_clock::now();
        Fl::add_timeout(kTickInterval, _tick_cb, this);
        return true;
    }

    bool Benchmark::succeeded() const
    {
        return _success;
    }

    void Benchmark::_tick_cb(void* data)
    {
        static_cast<Benchmark*>(data)->_tick();
    }

    void Benchmark::_tick()
    {
        const auto now = std::chrono::steady_clock::now();
        const std::chrono::duration<double> elapsed = now - _startTime;

        double fps = 0.0;
        uint64_t dropped = 0;
        _ui->uiView->getPlaybackStats(fps, dropped);

        if (!_warm)
        {
            if (elapsed.count() >= kWarmupSeconds)
            {
                _warm = true;
                _startTime = now;
                _droppedStart = dropped;
            }
        }
        else
        {
            if (fps > 0.0)
                _fps.push_back(fps);

            if (elapsed.count() >= _seconds)
            {
                _report();
                exit_cb(nullptr, _ui);
                return;
            }
        }
        Fl::repeat_timeout(kTickInterval, _tick_cb, this);
    }

    void Benchmark::_note(const std::string& msg)
    {
        std::cerr << "mrv2 benchmark: " << msg << std::endl;
        _context->log("mrv::Benchmark", msg);
    }

    void Benchmark::_report()
    {
        auto player = _ui->uiView->getTimelinePlayer();
        if (!player || _fps.empty())
        {
            _note("no samples");
            return;
        }

        double fps = 0.0;
        uint64_t dropped = 0;
        _ui->uiView->getPlaybackStats(fps, dropped);
        // The viewport may have reset its count during the run.
        if (dropped >= _droppedStart)
            dropped -= _droppedStart;

        std::sort(_fps.begin(), _fps.end());
        const double mean =
            std::accumulate(_fps.begin(), _fps.end(), 0.0) / _fps.size();
        const size_t lowCount = std::max<size_t>(1, _fps.size() / 10);
        const double low =
            std::accumulate(_fps.begin(), _fps.begin() + lowCount, 0.0) /
            lowCount;

        char buf[256];
        snprintf(buf, sizeof(buf), "%zu samples over %.1fs",
                 _fps.size(), _seconds);
        _note(buf);
        snprintf(buf, sizeof(buf),
                 "playback %.2f FPS of %.2f requested (slowest tenth %.2f)",
                 mean, player->speed(), low);
        _note(buf);
        snprintf(buf, sizeof(buf), "dropped frames %llu",
                 static_cast<unsigned long long>(dropped));
        _note(buf);
        _success = true;
    }
} // namespace mrv
