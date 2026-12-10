// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#ifndef __EMSCRIPTEN__
#    error "The WebCodecs plugin is only available when building for WebAssembly."
#endif

//#define DEBUG_CODEC 1

#include <tlIO/WebCodecs.h>

#include <tlCore/Audio.h>
#include <tlCore/LogSystem.h>

#include <emscripten.h>
#include <emscripten/em_js.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <iostream>
#include <sstream>
#include <cstring>
#include <list>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

// The worker indexes the block by hand; these are the offsets it uses.
#define TL_CHECK(member, offset) \
    static_assert(offsetof(tl::webcodecs::Control, member) == offset, #member)
TL_CHECK(requestSeq, 0);
TL_CHECK(command, 4);
TL_CHECK(time, 8);
TL_CHECK(dataPtr, 16);
TL_CHECK(dataCap, 20);
TL_CHECK(responseSeq, 24);
TL_CHECK(format, 28);
TL_CHECK(deliveredTime, 32);
TL_CHECK(width, 40);
TL_CHECK(height, 44);
TL_CHECK(frameCount, 48);
TL_CHECK(duration, 56);
TL_CHECK(frameDuration, 64);
TL_CHECK(mode, 72);
TL_CHECK(textureName, 76);
static_assert(sizeof(tl::webcodecs::Control) == 80, "Control size");
#undef TL_CHECK

// Runs on the main thread (see Session::open): the worker, and the
// import of its frames into WebGPU.
EM_JS(void, tlWebCodecsStart,
    (int handle, void* ctrl, const char* urlPtr, int audio, void* device),
{
        var url = UTF8ToString(urlPtr);
        // A file in the wasm filesystem becomes a blob: once per file (and
        // size and time), so that the video and audio readers, and every
        // reopen, share one URL, and so one demux in the worker.
        try
        {
            // A URL is never a file in the wasm filesystem.
            // (No backslash and no double slash in the pattern: this body
            // goes through the C++ preprocessor, where // is a comment.)
            if (!/^[a-z][a-z0-9+.-]*:[/][/]/i.test(url) &&
                FS.analyzePath(url).exists)
            {
                var st = FS.stat(url);
                var key = url + ':' + st.size + ':' + st.mtime.getTime();
                var blobs = Module.tlWebCodecsBlobs ||
                            (Module.tlWebCodecsBlobs = {});
                if (!blobs[key])
                {
                    blobs[key] = URL.createObjectURL(new Blob(
                        [FS.readFile(url)],
                        { type: 'video/mp4' }));
                }
                url = blobs[key];
            }
        }
        catch (e) {}
        if (!/^(blob|data):/.test(url))
        {
            url = new URL(url, self.location.href).href;
        }
        var wc = Module.tlWebCodecs;
        if (!wc)
        {
            wc = Module.tlWebCodecs = {
                // A worker the page created while it was idle is the
                // one that can run while the main thread is blocked.
                worker: globalThis.__tlWCWorker || new Worker(
                    globalThis.__tlWCWorkerUrl ||
                    Module.webCodecsWorkerUrl ||
                    'WebCodecsWorker.js'),
                device: null
            };
            globalThis.__tlWCWorker = wc.worker;
            wc.worker.onerror = function(e)
            {
                console.error('tl::webcodecs: worker error: ' +
                              (e.message || e.filename || 'failed to load'));
            };
            wc.worker.onmessageerror = function(e)
            {
                console.error('tl::webcodecs: worker message error');
            };
            // Frames sent whole by the worker: copy into
            // the texture, answer for the worker.
            wc.worker.onmessage = function(e)
            {
                var d = e.data;
                if (!d || !d.frame)
                {
                    return;
                }
                var i32 = new Int32Array(
                    HEAP32.buffer, d.ctrl, 20);
                var f64 = new Float64Array(
                    HEAP32.buffer, d.ctrl, 10);
                var frame = d.frame;
                var ok = false;
                try
                {
                    var w = frame.displayWidth;
                    var h = frame.displayHeight;
                    var tex = Module._tlWebCodecsAcquire(
                        d.ctrl, w, h);
                    if (tex && wc.device)
                    {
                        // flipY: the CPU path delivers
                        // bottom-up rows; stay the same.
                        wc.device.queue
                            .copyExternalImageToTexture(
                                { source: frame,
                                  flipY: true },
                                { texture:
                                  WebGPU.getJsObject(tex) },
                                [w, h]);
                        ok = true;
                    }
                }
                catch (err)
                {
                    console.error(
                        'tl::webcodecs: import:', err);
                }
                if (ok)
                {
                    // \@bug: copyExternalImageToTexture() occasionally samples a frame
                    // that is not resolved yet and yields black. Drawing the frame into a
                    // software canvas forces it to be resolved. Keep willReadFrequently.
                    try
                    {
                        if (!wc.sync)
                        {
                            wc.sync = new OffscreenCanvas(1, 1);
                            wc.syncCtx = wc.probe.getContext(
                                '2d', { willReadFrequently: true });
                        }
                        wc.syncCtx.drawImage(frame, 0, 0, 1, 1);
                    }
                    catch (err) {}
                }
                frame.close();
                f64[4] = d.ts;
                i32[7] = ok ? 2 : -1;
                Atomics.store(i32, 6, d.seq);
                Atomics.notify(i32, 6);
            };
        }
        if (device)
        {
            wc.device = WebGPU.getJsObject(device);;
            if (wc.device && !wc.errListener)
            {
                wc.errListener = true;
                wc.device.addEventListener('uncapturederror', function (e)
                {
                    console.error('tl::webcodecs: WebGPU:', e.error.message);
                });
            }
        }
        wc.worker.postMessage({
            memory: wasmMemory,
            handle: handle,
            ctrl: ctrl,
            url: url,
            audio: !!audio
        });

});

// Logs from the calling thread, straight to the console. std::cerr from a
// pthread is relayed through the main thread, which may be blocked.
EM_JS(void, tlWebCodecsLog, (const char* msg), { console.log(UTF8ToString(msg)); });

struct TlWcLog
{
    std::ostringstream s;
    TlWcLog() {}
    template <typename T> TlWcLog& operator<<(const T& v) { s << v; return *this; }
    ~TlWcLog() { tlWebCodecsLog(s.str().c_str()); }
};

namespace tl
{
    namespace webcodecs
    {
        namespace
        {
            constexpr int openTimeoutMs = 20000;
            // A movie on another host: the first bytes, its size, and its
            // header, which can be at the end of the file.
            constexpr int openRemoteTimeoutMs = 120000;
            constexpr int readTimeoutMs = 30000;
            constexpr const char* texturesOption = "WebCodecs/Textures";
            constexpr size_t maxFreeTextures = 64;

            // ----------------------------------------------------------------
            //  GPU frame pool. Textures are created and destroyed on the main
            //  thread only (WebGPU calls stay there); other threads only move
            //  shared_ptrs around.
            // ----------------------------------------------------------------
            struct Sink
            {
                std::mutex mutex;
                std::vector<std::shared_ptr<wgpu::Texture> > free;
                std::map<int, std::shared_ptr<wgpu::Texture> > pending;
                int next = 1;
            };

            Fl_WebGPU_Context* g_context = nullptr;
            std::mutex g_mutex;
            std::map<const Control*, std::shared_ptr<Sink> > g_sinks;
            std::atomic<int32_t> g_nextHandle{1};

            // Positions are "the reader's own time".
            double snapRate(double r)
            {
                static const double common[] = {
                    24000.0 / 1001.0, 24.0, 25.0, 30000.0 / 1001.0, 30.0,
                    48.0, 50.0, 60000.0 / 1001.0, 60.0, 120.0};
                for (double c : common)
                {
                    if (std::abs(r - c) / c < 3e-4)
                    {
                        return c;
                    }
                }
                return r;
            }

            // ----------------------------------------------------------------
            //  One session with the worker: the control block, the handshake.
            // ----------------------------------------------------------------
            class Session
            {
            public:
                explicit Session(bool textures) :
                    _c(new Control),
                    _handle(g_nextHandle++)
                {
                    if (textures)
                    {
                        _sink = std::make_shared<Sink>();
                        std::lock_guard<std::mutex> l(g_mutex);
                        g_sinks[_c] = _sink;
                    }
                }

                ~Session()
                {
#if DEBUG_CODEC
                    TlWcLog() << "tl::webcodecs: close handle " << _handle;
#endif
                    if (_opened)
                    {
                        // The worker polls the block until it sees this, so
                        // the block is deliberately never freed (80 bytes).
                        __atomic_store_n(&_c->command, 2, __ATOMIC_SEQ_CST);
                        __atomic_store_n(
                            &_c->requestSeq, ++_seq, __ATOMIC_SEQ_CST);
                    }
                    if (_sink)
                    {
                        MAIN_THREAD_ASYNC_EM_ASM(
                            { Module._tlWebCodecsRelease($0); }, _c);
                    }
                }

                bool stopped() const { return _stop; }
                int handle() const { return _handle; }

                void stop() { _stop = true; }
                const Control& control() const { return *_c; }

                //! Open the file in the worker. False on timeout; otherwise
                //! check control().width (0 = failed, or no audio track).
                bool open(const std::string& url, bool audio)
                {
                    void* device = (_sink && g_context) ? g_context->device
                                                        : nullptr;
                    const int32_t handle = _handle;
                    Control* ctrl = _c;
                    const int audioFlag = audio ? 1 : 0;
                    // The system queue, not a private one: the main thread
                    // drains it even while it is blocked in a future::get()
                    // (a private ProxyingQueue only runs when the main thread
                    // returns to the event loop).
                    struct StartArgs
                    {
                        int handle;
                        Control* ctrl;
                        std::string url;
                        int audio;
                        void* device;
                    };
#if DEBUG_CODEC
                    TlWcLog() << "tl::webcodecs: open handle " << handle
                              << " audio=" << audio << " url=" << url;
#endif
                    emscripten_proxy_async(
                        emscripten_proxy_get_system_queue(),
                        emscripten_main_runtime_thread_id(),
                        [](void* arg)
                        {
                            std::unique_ptr<StartArgs> a(
                                static_cast<StartArgs*>(arg));
                            tlWebCodecsStart(
                                a->handle, a->ctrl, a->url.c_str(), a->audio,
                                a->device);
                        },
                        new StartArgs{handle, ctrl, url, audioFlag, device});
                    _opened = true;
                    const bool remote = 0 == url.compare(0, 4, "http");
                    return wait(
                        1, remote ? openRemoteTimeoutMs : openTimeoutMs);
                }

                //! Ask for a frame (time in microseconds) or an audio window
                //! (time in samples) and wait for the answer. The worker
                //! writes into dst, which must stay alive until this returns
                //! true -- or, after a timeout, until the next answer.
                bool request(
                    double time, void* dst, size_t cap, bool textures,
                    int timeoutMs)
                {
                    Control& c = *_c;
                    c.time = time;
                    c.dataPtr = static_cast<uint32_t>(
                        reinterpret_cast<uintptr_t>(dst));
                    c.dataCap = static_cast<uint32_t>(cap);
                    c.mode = textures ? 1 : 0;
                    __atomic_store_n(&c.command, 1, __ATOMIC_SEQ_CST);
                    // The first request is 2: 1 is the open's response, and
                    // the worker must not mistake it for an answer.
                    const int32_t seq = ++_seq;
                    __atomic_store_n(&c.requestSeq, seq, __ATOMIC_SEQ_CST);
                    return wait(seq, timeoutMs);
                }

                //! The texture the main thread delivered, if any.
                std::shared_ptr<wgpu::Texture> take(int name)
                {
                    std::shared_ptr<wgpu::Texture> out;
                    if (_sink)
                    {
                        std::lock_guard<std::mutex> l(_sink->mutex);
                        auto i = _sink->pending.find(name);
                        if (i != _sink->pending.end())
                        {
                            out = i->second;
                        }
                        // Whatever else is pending is stale.
                        _sink->pending.clear();
                    }
                    return out;
                }

            private:
                bool wait(int32_t seq, int timeoutMs)
                {
                    using clock = std::chrono::steady_clock;
                    const auto end =
                        clock::now() + std::chrono::milliseconds(timeoutMs);
                    for (;;)
                    {
                        const int32_t cur = __atomic_load_n(
                            &_c->responseSeq, __ATOMIC_ACQUIRE);
                        if (cur == seq)
                        {
                            return true;
                        }
                        if (_stop)
                        {
                            return false;
                        }
                        const double left =
                            std::chrono::duration<double, std::milli>(
                                end - clock::now())
                                .count();
                        if (left <= 0.0)
                        {
                            return false;
                        }
                        // Slices, so that stop() is noticed.
                        emscripten_futex_wait(
                            &_c->responseSeq, cur, std::min(left, 100.0));
                    }
                }

                Control* _c = nullptr;
                int32_t _handle = 0;
                int32_t _seq = 1;
                std::atomic<bool> _stop{false};
                bool _opened = false;
                std::shared_ptr<Sink> _sink;
            };

            std::string urlOf(const file::Path& path) { return path.get(); }

            bool wantsTextures(const io::Options& options)
            {
                auto i = options.find(texturesOption);
                return i != options.end() && "1" == i->second && g_context;
            }
        } // namespace

        void pump() {}

        void setContext(Fl_WebGPU_Context* context)
        {
            std::lock_guard<std::mutex> l(g_mutex);
            g_context = context;
        }

        // ====================================================================
        //  VideoRead
        // ====================================================================

        struct VideoRead::Private
        {
            std::string url;
            bool textures = false;
            std::unique_ptr<Session> session;

            bool valid = false;
            double rate = 24.0;
            int frameCount = 0;
            io::Info info;
            // getInfo() is called again for every request the timeline
            // makes, so it cannot hand out a promise's one future: each
            // call gets its own, ready at once once the open is done.
            std::mutex infoMutex;
            bool infoReady = false;
            std::vector<std::promise<io::Info> > infoWaiters;

            struct Request
            {
                OTIO_NS::RationalTime time;
                std::promise<io::VideoData> promise;
            };
            std::list<Request> requests;
            std::optional<io::Playhead> playhead;
            std::mutex mutex;
            std::condition_variable cv;
            std::atomic<bool> running{true};
            std::thread thread;

            std::string error;
            std::atomic<size_t> errorCount{0};
            // Kept after a timeout: the worker may still write into it.
            std::shared_ptr<image::Image> orphan;
            int logged = 0;
            std::atomic<int> requestsLogged{0};

            void fail(const std::string& message)
            {
#if DEBUG_CODEC
                TlWcLog() << "tl::webcodecs: " << message;
#endif
                std::lock_guard<std::mutex> l(mutex);
                if (error.empty())
                {
                    error = message;
                }
                ++errorCount;
            }

            // The frame has gone by, or is going: a playing playhead has
            // passed the frame's interval.
            bool passed(const OTIO_NS::RationalTime& t) const
            {
                if (!playhead || !playhead->playing)
                {
                    return false;
                }
                const double frame = 1.0 / rate;
                const double at = t.to_seconds();
                const double head = playhead->time.to_seconds();
                return playhead->reverse ? (at - frame >= head)
                                         : (at + frame <= head);
            }

            io::VideoData read(const OTIO_NS::RationalTime& time)
            {
                io::VideoData out;
                out.time = time;
                // Missing until a frame is delivered: whatever goes wrong
                // below, the media did not give this frame, and the policy
                // decides what is shown in its place.
                out.missing = true;
                if (!valid)
                {
                    return out;
                }
                const Control& c = session->control();
                const int w = c.width;
                const int h = c.height;

                // Half a frame in: the decoder's timestamps are rounded
                // microseconds, and the middle of the frame is safe either
                // way.
                const double v = time.rescaled_to(rate).value();
                const int index = std::max(
                    0,
                    std::min(
                        frameCount - 1, static_cast<int>(std::floor(v + 1e-4))));
                const double us = (index + 0.5) * 1e6 / rate;

                std::shared_ptr<image::Image> image;
                uint8_t* dst = nullptr;
                size_t cap = 0;
                if (!textures)
                {
                    image = image::Image::create(info.video[0]);
                    dst = image->getData();
                    cap = image->getDataByteCount();
                }
                const auto t0 = std::chrono::steady_clock::now();
                const bool ok = session->request(us, dst, cap, textures,
                                                 readTimeoutMs);
                const double ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - t0).count();
                if (!ok)
                {
                    orphan = image;
                    fail(std::string(session->stopped() ?
                                     "WebCodecs: read cancelled (reader destroyed) " :
                                     "WebCodecs: timed out reading ") +
                         url + " handle " + std::to_string(session->handle()) +
                         " after " + std::to_string(ms) + "ms");
                    return out;
                }
                orphan.reset();

                const int32_t format = __atomic_load_n(
                    &session->control().format, __ATOMIC_ACQUIRE);
                if (logged < 5)
                {
                    ++logged;
                }
                if (format < 0 || session->control().deliveredTime < 0.0)
                {
                    fail("WebCodecs: no frame at " + std::to_string(us) + "us");
                    return out;
                }
                if (0 == format && image)
                {
                    out.image = image;
                    out.missing = false;
                }
                else if (1 == format && image)
                {
                    // The browser would not convert: planar 4:2:0 as decoded.
                    auto yuv = image::Image::create(
                        image::Info(w, h, image::PixelType::YUV_420P_U8));
                    std::memcpy(
                        yuv->getData(), image->getData(),
                        std::min(
                            yuv->getDataByteCount(),
                            image->getDataByteCount()));
                    out.image = yuv;
                    out.missing = false;
                }
                else if (2 == format)
                {
                    auto lease = session->take(session->control().textureName);
                    if (!lease)
                    {
                        fail("WebCodecs: lost a GPU frame");
                        return out;
                    }
                    // The frame rides in VideoData::gpuFrame. The image is
                    // a 1x1 stand-in, so that code which treats a null image
                    // as "no frame" still sees one; the size is the
                    // texture's.
                    out.image = image::Image::create(
                        image::Info(1, 1, image::PixelType::RGBA_U8));
                    out.gpuFrame = lease;
                    out.missing = false;
                }
                return out;
            }
        };

        VideoRead::VideoRead() :
            _p(new Private)
        {}

        VideoRead::~VideoRead()
        {
            TLRENDER_P();
            p.running = false;
            if (p.session)
            {
                p.session->stop();
            }
            p.cv.notify_all();
            if (p.thread.joinable())
            {
                p.thread.join();
            }
            for (auto& r : p.requests)
            {
                io::VideoData d;
                d.time = r.time;
                r.promise.set_value(d);
            }
        }

        void VideoRead::_init(
            const file::Path& path,
            const std::vector<file::MemoryRead>& mem,
            const io::Options& options,
            const std::shared_ptr<log::System>& logSystem)
        {
            IVideoRead::_init(path, mem, options, logSystem);
            TLRENDER_P();
            // The worker reads URLs, not memory blocks (see notes).
            p.url = urlOf(path);
            p.textures = wantsTextures(options);
            p.session = std::make_unique<Session>(p.textures);
            p.thread = std::thread([this] { _run(); });
        }

        std::shared_ptr<VideoRead> VideoRead::create(
            const file::Path& path,
            const std::vector<file::MemoryRead>& mem,
            const io::Options& options,
            const std::shared_ptr<log::System>& logSystem)
        {
            auto out = std::shared_ptr<VideoRead>(new VideoRead);
            out->_init(path, mem, options, logSystem);
            return out;
        }

        std::future<io::Info> VideoRead::getInfo()
        {
            TLRENDER_P();
            std::promise<io::Info> promise;
            auto out = promise.get_future();
            std::lock_guard<std::mutex> l(p.infoMutex);
            if (p.infoReady)
            {
                promise.set_value(p.info);
            }
            else
            {
                p.infoWaiters.push_back(std::move(promise));
            }
            return out;
        }

        std::future<io::VideoData> VideoRead::readVideo(
            const OTIO_NS::RationalTime& time, const io::Options&)
        {
            TLRENDER_P();
            Private::Request r;
            r.time = time;
            if (p.requestsLogged < 5)
            {
                ++p.requestsLogged;
            }
            auto out = r.promise.get_future();
            {
                std::lock_guard<std::mutex> l(p.mutex);
                p.requests.push_back(std::move(r));
            }
            p.cv.notify_one();
            return out;
        }

        void VideoRead::setPlayhead(const std::optional<io::Playhead>& value)
        {
            TLRENDER_P();
            std::lock_guard<std::mutex> l(p.mutex);
            p.playhead = value;
        }

        void VideoRead::cancelRequests()
        {
            TLRENDER_P();
            std::list<Private::Request> cancelled;
            {
                std::lock_guard<std::mutex> l(p.mutex);
                cancelled.swap(p.requests);
            }
            // The request in flight with the worker cannot be recalled.
            for (auto& r : cancelled)
            {
                io::VideoData d;
                d.time = r.time;
                r.promise.set_value(d);
            }
        }

        std::string VideoRead::getError() const
        {
            std::lock_guard<std::mutex> l(_p->mutex);
            return _p->error;
        }

        size_t VideoRead::getErrorCount() const
        {
            return _p->errorCount;
        }

        void VideoRead::_run()
        {
            TLRENDER_P();
#if DEBUG_CODEC
            TlWcLog() << "tl::webcodecs: opening video " << p.url
                      << (p.textures ? " (textures)" : " (cpu)");
#endif
            const bool answered = p.session->open(p.url, false);
            const Control& c = p.session->control();
            if (answered && c.width > 0 && c.height > 0 && c.frameCount > 0 &&
                c.duration > 0.0)
            {
                p.frameCount = c.frameCount;
                p.rate = snapRate(c.frameCount * 1e6 / c.duration);
                p.info.video.push_back(
                    image::Info(c.width, c.height, image::PixelType::RGBA_U8));
                p.info.videoTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, p.rate),
                    OTIO_NS::RationalTime(c.frameCount, p.rate));
                p.valid = true;
            }
            else
            {
                p.fail("WebCodecs: could not open " + p.url);
            }
            {
                std::lock_guard<std::mutex> l(p.infoMutex);
                p.infoReady = true;
                for (auto& w : p.infoWaiters)
                {
                    w.set_value(p.info);
                }
                p.infoWaiters.clear();
            }

            while (p.running)
            {
                std::list<Private::Request> declined;
                Private::Request request;
                bool have = false;
                {
                    std::unique_lock<std::mutex> l(p.mutex);
                    p.cv.wait(
                        l, [&p] { return !p.running || !p.requests.empty(); });
                    if (!p.running)
                    {
                        break;
                    }
                    // Playing: what the playhead has passed is declined, not
                    // decoded. Stopped: first come, first served.
                    for (auto i = p.requests.begin(); i != p.requests.end();)
                    {
                        auto next = std::next(i);
                        if (p.passed(i->time))
                        {
                            declined.splice(declined.end(), p.requests, i);
                        }
                        i = next;
                    }
                    if (!p.requests.empty())
                    {
                        request = std::move(p.requests.front());
                        p.requests.pop_front();
                        have = true;
                    }
                }
                for (auto& r : declined)
                {
#ifdef DEBUG_CODEC
                    TlWcLog() << "tl::webcodecs: declined "
                              << r.time.to_seconds();
#endif
                    io::VideoData d;
                    d.time = r.time;
                    d.declined = true;
                    r.promise.set_value(d);
                }
                if (have)
                {
                    request.promise.set_value(p.read(request.time));
                }
            }
        }

        // ====================================================================
        //  AudioRead
        // ====================================================================

        struct AudioRead::Private
        {
            std::string url;
            std::unique_ptr<Session> session;

            bool valid = false;
            int rate = 0;
            io::Info info;
            // getInfo() is called again for every request the timeline
            // makes, so it cannot hand out a promise's one future: each
            // call gets its own, ready at once once the open is done.
            std::mutex infoMutex;
            bool infoReady = false;
            std::vector<std::promise<io::Info> > infoWaiters;

            struct Request
            {
                OTIO_NS::TimeRange range;
                std::promise<io::AudioData> promise;
            };
            std::list<Request> requests;
            std::mutex mutex;
            std::condition_variable cv;
            std::atomic<bool> running{true};
            std::thread thread;

            std::string error;
            std::atomic<size_t> errorCount{0};
            std::shared_ptr<audio::Audio> orphan;
        };

        AudioRead::AudioRead() :
            _p(new Private)
        {}

        AudioRead::~AudioRead()
        {
            TLRENDER_P();
            p.running = false;
            if (p.session)
            {
                p.session->stop();
            }
            p.cv.notify_all();
            if (p.thread.joinable())
            {
                p.thread.join();
            }
            for (auto& r : p.requests)
            {
                io::AudioData d;
                d.time = r.range.start_time();
                r.promise.set_value(d);
            }
        }

        void AudioRead::_init(
            const file::Path& path,
            const std::vector<file::MemoryRead>& mem,
            const io::Options& options,
            const std::shared_ptr<log::System>& logSystem)
        {
            IAudioRead::_init(path, mem, options, logSystem);
            TLRENDER_P();
            p.url = urlOf(path);
            p.session = std::make_unique<Session>(false);
            p.thread = std::thread([this] { _run(); });
        }

        std::shared_ptr<AudioRead> AudioRead::create(
            const file::Path& path,
            const std::vector<file::MemoryRead>& mem,
            const io::Options& options,
            const std::shared_ptr<log::System>& logSystem)
        {
            auto out = std::shared_ptr<AudioRead>(new AudioRead);
            out->_init(path, mem, options, logSystem);
            return out;
        }

        std::future<io::Info> AudioRead::getInfo()
        {
            TLRENDER_P();
            std::promise<io::Info> promise;
            auto out = promise.get_future();
            std::lock_guard<std::mutex> l(p.infoMutex);
            if (p.infoReady)
            {
                promise.set_value(p.info);
            }
            else
            {
                p.infoWaiters.push_back(std::move(promise));
            }
            return out;
        }

        std::future<io::AudioData> AudioRead::readAudio(
            const OTIO_NS::TimeRange& range, const io::Options&)
        {
            TLRENDER_P();
            Private::Request r;
            r.range = range;
            auto out = r.promise.get_future();
            {
                std::lock_guard<std::mutex> l(p.mutex);
                p.requests.push_back(std::move(r));
            }
            p.cv.notify_one();
            return out;
        }

        void AudioRead::cancelRequests()
        {
            TLRENDER_P();
            std::list<Private::Request> cancelled;
            {
                std::lock_guard<std::mutex> l(p.mutex);
                cancelled.swap(p.requests);
            }
            for (auto& r : cancelled)
            {
                io::AudioData d;
                d.time = r.range.start_time();
                r.promise.set_value(d);
            }
        }

        std::string AudioRead::getError() const
        {
            std::lock_guard<std::mutex> l(_p->mutex);
            return _p->error;
        }

        size_t AudioRead::getErrorCount() const
        {
            return _p->errorCount;
        }

        void AudioRead::_run()
        {
            TLRENDER_P();
            const bool answered = p.session->open(p.url, true);
            const Control& c = p.session->control();
            if (answered && c.width > 0 && c.height > 0)
            {
                // The worker reports the sample rate, the channel count
                // and the total samples.
                p.rate = c.width;
                p.info.audio = audio::Info(
                    c.height, audio::DataType::F32, c.width);
                p.info.audioTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, p.rate),
                    OTIO_NS::RationalTime(c.frameCount, p.rate));
                p.valid = true;
            }
            else if (!answered)
            {
                std::lock_guard<std::mutex> l(p.mutex);
                p.error = "WebCodecs: timed out opening " + p.url;
                ++p.errorCount;
            }
            // else: no audio track. That is an answer, not an error.
            {
                std::lock_guard<std::mutex> l(p.infoMutex);
                p.infoReady = true;
                for (auto& w : p.infoWaiters)
                {
                    w.set_value(p.info);
                }
                p.infoWaiters.clear();
            }

            while (p.running)
            {
                Private::Request request;
                {
                    std::unique_lock<std::mutex> l(p.mutex);
                    p.cv.wait(
                        l, [&p] { return !p.running || !p.requests.empty(); });
                    if (!p.running)
                    {
                        break;
                    }
                    request = std::move(p.requests.front());
                    p.requests.pop_front();
                }
                io::AudioData out;
                out.time = request.range.start_time();
                if (p.valid)
                {
                    const double start =
                        std::llround(request.range.start_time()
                                         .rescaled_to(p.rate)
                                         .value());
                    const int64_t count = std::max<int64_t>(
                        0,
                        std::llround(request.range.duration()
                                         .rescaled_to(p.rate)
                                         .value()));
                    auto audio = audio::Audio::create(p.info.audio, count);
                    const size_t bytes =
                        static_cast<size_t>(count) * p.info.audio.channelCount *
                        sizeof(float);
                    if (p.session->request(
                            start, audio->getData(), bytes, false,
                            readTimeoutMs))
                    {
                        p.orphan.reset();
                        if (p.session->control().deliveredTime < 0.0)
                        {
                            audio->zero();
                            ++p.errorCount;
                        }
                    }
                    else
                    {
                        p.orphan = audio;
                        audio = audio::Audio::create(p.info.audio, count);
                        audio->zero();
                        ++p.errorCount;
                    }
                    out.audio = audio;
                }
                request.promise.set_value(out);
            }
        }

        // ====================================================================
        //  ReadPlugin
        // ====================================================================

        ReadPlugin::ReadPlugin() {}

        std::shared_ptr<ReadPlugin>
        ReadPlugin::create(const std::shared_ptr<log::System>& logSystem)
        {
            auto out = std::shared_ptr<ReadPlugin>(new ReadPlugin);
            // mp4box.js reads ISO BMFF only.
            out->_init(
                "WebCodecs",
                {{".mp4", io::FileType::Movie},
                 {".m4v", io::FileType::Movie},
                 {".mov", io::FileType::Movie}},
                logSystem);
            return out;
        }

        std::shared_ptr<io::IVideoRead> ReadPlugin::videoRead(
            const file::Path& path,
            const std::vector<file::MemoryRead>& mem,
            const io::Options& options)
        {
            return VideoRead::create(
                path, mem, options, _logSystem.lock());
        }

        std::shared_ptr<io::IAudioRead> ReadPlugin::audioRead(
            const file::Path& path,
            const std::vector<file::MemoryRead>& mem,
            const io::Options& options)
        {
            return AudioRead::create(
                path, mem, options, _logSystem.lock());
        }
    } // namespace webcodecs
} // namespace tl

// ============================================================================
//  Called from the main thread by the JS that receives the worker's frames.
// ============================================================================

//! Find (or make) a texture for the frame, hand back the WGPUTexture for JS
//! to copy into, and park the lease where the reader will find it.
extern "C" EMSCRIPTEN_KEEPALIVE WGPUTexture
tlWebCodecsAcquire(tl::webcodecs::Control* key, int w, int h)
{
    using namespace tl;
    using namespace tl::webcodecs;

    std::shared_ptr<Sink> sink;
    Fl_WebGPU_Context* context = nullptr;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        auto i = g_sinks.find(key);
        if (i != g_sinks.end())
        {
            sink = i->second;
        }
        context = g_context;
    }
    if (!sink || !context || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    try
    {
        std::shared_ptr<wgpu::Texture> texture;
        {
            std::lock_guard<std::mutex> l(sink->mutex);
            // Main thread: the place to let go of what no longer fits.
            while (sink->free.size() > maxFreeTextures)
            {
                sink->free.erase(sink->free.begin());
            }
            for (auto i = sink->free.begin(); i != sink->free.end(); ++i)
            {
                if ((*i)->getWidth() == w && (*i)->getHeight() == h)
                {
                    texture = *i;
                    sink->free.erase(i);
                    break;
                }
            }
        }
        if (!texture)
        {
            wgpu::TextureOptions options;
            // copyExternalImageToTexture() needs RenderAttachment.
            options.usage = WGPUTextureUsage_CopyDst |
                            WGPUTextureUsage_TextureBinding |
                            WGPUTextureUsage_RenderAttachment;
            texture = wgpu::Texture::create(
                *context, image::Info(w, h, image::PixelType::RGBA_U8),
                options);
        }
        // The lease: when the last holder lets go, the texture goes back to
        // the pool instead of being destroyed (which is main thread only).
        std::shared_ptr<wgpu::Texture> lease(
            texture.get(),
            [sink, texture](wgpu::Texture*)
            {
                std::lock_guard<std::mutex> l(sink->mutex);
                sink->free.push_back(texture);
            });
        {
            std::lock_guard<std::mutex> l(sink->mutex);
            const int name = sink->next++;
            sink->pending[name] = lease;
            key->textureName = name;
        }
        return texture->getTexture();
    }
    catch (const std::exception& e)
    {
#if DEBUG_CODEC
        TlWcLog() << "tl::webcodecs: texture: " << e.what();
#endif
        return nullptr;
    }
}

//! A session is gone: forget its pool. Textures still leased out return to
//! it and go with it.
extern "C" EMSCRIPTEN_KEEPALIVE void
tlWebCodecsRelease(tl::webcodecs::Control* key)
{
    using namespace tl::webcodecs;
    std::shared_ptr<Sink> sink;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        auto i = g_sinks.find(key);
        if (i != g_sinks.end())
        {
            sink = i->second;
            g_sinks.erase(i);
        }
    }
    if (sink)
    {
        std::lock_guard<std::mutex> l(sink->mutex);
        sink->free.clear();
        sink->pending.clear();
    }
}
