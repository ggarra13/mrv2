// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlIO/Read.h>

#include <tlWGPU/Texture.h>

#include <chrono>
#include <cstddef>
#include <future>
#include <cstdint>
#include <memory>
#include <optional>

namespace tl
{
    //! WebCodecs read plugin (WebAssembly only).
    //!
    //! The decode half lives in WebCodecsWorker.js: it fetches, demuxes with
    //! mp4box.js and decodes with VideoDecoder/AudioDecoder. The reader's
    //! thread and that worker share the wasm heap; a request goes through the
    //! Control block below and the pixels/samples land directly in the
    //! image/audio buffer the reader handed over.
    //!
    //! Two ways for video to arrive:
    //!   - CPU (default): the worker copies RGBA (or planar 4:2:0 where the
    //!     browser will not convert) into an image::Image.
    //!   - GPU (option "WebCodecs/Textures" = "1"): the VideoFrame goes to the
    //!     main thread, which copies it into a wgpu::Texture with
    //!     copyExternalImageToTexture(). No GPU->CPU readback. The Image in
    //!     VideoData is then only a placeholder; get the texture with
    //!     webcodecs::getTexture(). It travels in
    //!     VideoData::gpuFrame (see the patch to IO.h).
    namespace webcodecs
    {
        //! The control block shared with WebCodecsWorker.js. Keep in step with
        //! the layout comment at the top of that file (checked in the .cpp).
        //! For an audio session: width = sample rate, height = channel count,
        //! frameCount = total samples, and time = start sample.
        struct Control
        {
            int32_t requestSeq = 0;    //  0
            int32_t command = 0;       //  4  1 = request, 2 = close
            double time = 0.0;         //  8  microseconds (video)
            uint32_t dataPtr = 0;      // 16
            uint32_t dataCap = 0;      // 20
            int32_t responseSeq = 0;   // 24  1 is the open's response
            int32_t format = 0;        // 28  0 RGBA, 1 4:2:0, 2 texture, -1 failed
            double deliveredTime = 0.0;// 32  microseconds, or < 0
            int32_t width = 0;         // 40
            int32_t height = 0;        // 44
            int32_t frameCount = 0;    // 48
            int32_t reserved = 0;      // 52
            double duration = 0.0;     // 56  microseconds
            double frameDuration = 0.0;// 64  microseconds
            int32_t mode = 0;          // 72  1 = frames as textures
            int32_t textureName = 0;   // 76
        };

        //! Set the WebGPU context used for texture delivery. Call from the
        //! main thread before creating readers that ask for textures; the
        //! context must outlive them.
        void setContext(Fl_WebGPU_Context*);

        //! Kept for source compatibility; no longer needed. The readers now
        //! reach the main thread through Emscripten's system queue, which a
        //! main thread blocked in future::get() drains by itself.
        void pump();

        //! future::get() that polls; equivalent to get() now.
        template <typename T>
        T waitFor(std::future<T>& f)
        {
            while (f.wait_for(std::chrono::milliseconds(1)) !=
                   std::future_status::ready)
            {
                pump();
            }
            return f.get();
        }

        //! The texture of a GPU frame (null for a frame delivered in
        //! VideoData::image). It stays valid as long as the VideoData, or any
        //! copy of its gpuFrame, does; after that it returns to the reader's
        //! pool. The image of such a frame is a 1x1 stand-in: use the
        //! texture's size.
        inline std::shared_ptr<wgpu::Texture> getTexture(const io::VideoData& v)
        {
            return std::static_pointer_cast<wgpu::Texture>(v.gpuFrame);
        }

        //! WebCodecs video reader.
        class VideoRead : public io::IVideoRead
        {
        protected:
            void _init(
                const file::Path&, const std::vector<file::MemoryRead>&,
                const io::Options&, const std::shared_ptr<log::System>&);

            VideoRead();

        public:
            ~VideoRead() override;

            static std::shared_ptr<VideoRead> create(
                const file::Path&, const std::vector<file::MemoryRead>&,
                const io::Options&, const std::shared_ptr<log::System>&);

            std::future<io::Info> getInfo() override;
            std::future<io::VideoData> readVideo(
                const OTIO_NS::RationalTime&,
                const io::Options& = io::Options()) override;
            void setPlayhead(const std::optional<io::Playhead>&) override;
            void cancelRequests() override;
            std::string getError() const override;
            size_t getErrorCount() const override;

        private:
            void _run();

            TLRENDER_PRIVATE();
        };

        //! WebCodecs audio reader.
        class AudioRead : public io::IAudioRead
        {
        protected:
            void _init(
                const file::Path&, const std::vector<file::MemoryRead>&,
                const io::Options&, const std::shared_ptr<log::System>&);

            AudioRead();

        public:
            ~AudioRead() override;

            static std::shared_ptr<AudioRead> create(
                const file::Path&, const std::vector<file::MemoryRead>&,
                const io::Options&, const std::shared_ptr<log::System>&);

            std::future<io::Info> getInfo() override;
            std::future<io::AudioData> readAudio(
                const OTIO_NS::TimeRange&,
                const io::Options& = io::Options()) override;
            void cancelRequests() override;
            std::string getError() const override;
            size_t getErrorCount() const override;

        private:
            void _run();

            TLRENDER_PRIVATE();
        };

        //! WebCodecs read plugin: MP4/MOV (ISO BMFF) through the browser's
        //! decoders.
        class ReadPlugin : public io::IReadPlugin
        {
            TLRENDER_NON_COPYABLE(ReadPlugin);

        protected:
            ReadPlugin();

        public:
            static std::shared_ptr<ReadPlugin>
            create(const std::shared_ptr<log::System>&);

            using io::IReadPlugin::videoRead;
            using io::IReadPlugin::audioRead;

            std::shared_ptr<io::IVideoRead> videoRead(
                const file::Path&, const std::vector<file::MemoryRead>&,
                const io::Options& = io::Options()) override;

            std::shared_ptr<io::IAudioRead> audioRead(
                const file::Path&, const std::vector<file::MemoryRead>&,
                const io::Options& = io::Options()) override;
        };
    } // namespace webcodecs
} // namespace tl
