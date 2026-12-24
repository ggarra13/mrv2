// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// Copyright (c) 2024-Present Gonzalo Garramuño
// All rights reserved.

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <vector>

#include <tlIO/FFmpegReadPrivate.h>
#include <tlIO/IOMacros.h>

#include <tlCore/Path.h>
#include <tlCore/String.h>
#include <tlCore/StringFormat.h>

extern "C"
{
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <libavutil/opt.h>
} // extern "C"

#if defined(__APPLE__)
#include <VideoToolbox/VideoToolbox.h>
#endif // __APPLE__

namespace
{
    const char* kModule = "ffmpeg";

    // 0.25 s is a good default for scrubbing.  At 24 fps this is ~6 frames;
    // at 60 fps ~15 frames.  The canDecodeForward() logic still floors at
    // 2 frames so very low frame-rate material is not forced into tiny seeks.
    constexpr double kMaxForwardSkipSeconds = 0.25;

    static constexpr std::array<double, 16> valid_timecode_rates{
        { 1.0,
          12.0,
          23.97,
          23.976,
          23.98,
          24000.0 / 1001.0,
          24.0,
          25.0,
          29.97,
          30000.0 / 1001.0,
          30.0,
          48.0,
          50.0,
          59.94,
          60000.0 / 1001.0,
          60.0 }
    };

    bool is_valid_timecode_rate(double fps)
    {
        auto b = valid_timecode_rates.begin(), e = valid_timecode_rates.end();
        return std::find(b, e, fps) != e;
    }

}

namespace tl
{
    namespace ffmpeg
    {

        namespace
        {

            AVBufferRef* getFrameBuffer(size_t size)
            {
                static std::mutex mutex;
                static std::map<size_t, AVBufferPool*> pools;
                std::lock_guard<std::mutex> lock(mutex);
                auto& pool = pools[size];
                if (!pool)
                    pool = av_buffer_pool_init(size, nullptr);
                return pool ? av_buffer_pool_get(pool) : nullptr;
            }

            void setPrimariesFromAVColorPrimaries(int ffmpegPrimaries,
                                                  image::HDRData& hdrData)
            {
                using V2 = math::Vector2f;
                switch (ffmpegPrimaries)
                {
                case AVCOL_PRI_BT709:         // Also covers sRGB
                    hdrData.primaries = {
                        V2(0.640F, 0.330F),   // Red
                        V2(0.300F, 0.600F),   // Green
                        V2(0.150F, 0.060F),   // Blue
                        V2(0.3127F, 0.3290F)  // White D65
                    };
                    break;
                case AVCOL_PRI_BT470M:
                    hdrData.primaries = {
                        V2(0.670F, 0.330F),
                        V2(0.210F, 0.710F),
                        V2(0.140F, 0.080F),
                        V2(0.310F, 0.316F) // C (approx)
                    };
                    break;
                case AVCOL_PRI_BT470BG:
                case AVCOL_PRI_SMPTE170M:     // NTSC / PAL / SECAM
                    hdrData.primaries = {
                        V2(0.640F, 0.330F),
                        V2(0.290F, 0.600F),
                        V2(0.150F, 0.060F),
                        V2(0.3127F, 0.3290F)
                    };
                    break;
                case AVCOL_PRI_SMPTE240M:
                    hdrData.primaries = {
                        V2(0.630F, 0.340F),
                        V2(0.310F, 0.595F),
                        V2(0.155F, 0.070F),
                        V2(0.3127F, 0.3290F)
                    };
                    break;
                case AVCOL_PRI_FILM:
                    hdrData.primaries = {
                        V2(0.681F, 0.319F),
                        V2(0.243F, 0.692F),
                        V2(0.145F, 0.049F),
                        V2(0.310F, 0.316F) // Illuminant C
                    };
                    break;
                case AVCOL_PRI_BT2020:
                    hdrData.primaries = {
                        V2(0.708F, 0.292F),
                        V2(0.170F, 0.797F),
                        V2(0.131F, 0.046F),
                        V2(0.3127F, 0.3290F)
                    };
                    break;
                case AVCOL_PRI_SMPTE428: // CIE 1931 XYZ — chromaticities are undefined here
                    hdrData.primaries = {
                        V2(1.F, 1.F), // dummy, XYZ assumed linear in CIE space
                        V2(1.F, 1.F),
                        V2(1.F, 1.F),
                        V2(0.333F, 0.333F) // white (ish)
                    };
                    break;
                case AVCOL_PRI_SMPTE431: // DCI-P3 (DCI white)
                    hdrData.primaries = {
                        V2(0.680F, 0.320F),
                        V2(0.265F, 0.690F),
                        V2(0.150F, 0.060F),
                        V2(0.314F, 0.351F) // DCI white
                    };
                    break;
                case AVCOL_PRI_SMPTE432: // Display-P3 (D65 white)
                    hdrData.primaries = {
                        V2(0.680F, 0.320F),
                        V2(0.265F, 0.690F),
                        V2(0.150F, 0.060F),
                        V2(0.3127F, 0.3290F) // D65
                    };
                    break;
                case AVCOL_PRI_EBU3213:
                    hdrData.primaries = {
                        V2(0.630F, 0.340F),
                        V2(0.295F, 0.605F),
                        V2(0.155F, 0.077F),
                        V2(0.3127F, 0.3290F)
                    };
                    break;
                case AVCOL_PRI_UNSPECIFIED:
                case AVCOL_PRI_RESERVED:
                default:
                    // Safe fallback: Rec.709 primaries with D65
                    hdrData.primaries = {
                        V2(0.640F, 0.330F),
                        V2(0.300F, 0.600F),
                        V2(0.150F, 0.060F),
                        V2(0.3127F, 0.3290F)
                    };
                    break;
                }
            }



            image::EOTFType toEOTF(AVColorTransferCharacteristic trc)
            {
                image::EOTFType out = image::EOTFType::EOTF_BT709;
                switch (trc)
                {
                case AVCOL_TRC_SMPTE2084: // PQ (HDR10)
                    out = image::EOTFType::EOTF_BT2100_PQ;
                    break;
                case AVCOL_TRC_ARIB_STD_B67: // HLG
                    out = image::EOTFType::EOTF_BT2100_HLG;
                    break;
                case AVCOL_TRC_BT2020_10:
                case AVCOL_TRC_BT2020_12:
                    out = image::EOTFType::EOTF_BT2020;
                    break;
                case AVCOL_TRC_BT709:
                case AVCOL_TRC_SMPTE170M:
                case AVCOL_TRC_SMPTE240M:
                case AVCOL_TRC_IEC61966_2_4:
                case AVCOL_TRC_IEC61966_2_1:
                case AVCOL_TRC_BT1361_ECG:
                    out = image::EOTFType::EOTF_BT709;
                    break;
                default:
                    out = image::EOTFType::EOTF_BT601;
                }
                return out;
            }

            //! The frames of a WebP: one for each ANMF chunk of an animation,
            //! one for a still; zero for what is not a WebP.
            size_t countWebPFrames(const uint8_t* p, size_t size)
            {
                if (!p || size < 12 ||
                    std::memcmp(p, "RIFF", 4) != 0 ||
                    std::memcmp(p + 8, "WEBP", 4) != 0)
                {
                    return 0;
                }
                size_t frames = 0;
                size_t pos = 12;
                while (pos + 8 <= size)
                {
                    const uint32_t chunkSize =
                        static_cast<uint32_t>(p[pos + 4]) |
                        static_cast<uint32_t>(p[pos + 5]) << 8 |
                        static_cast<uint32_t>(p[pos + 6]) << 16 |
                        static_cast<uint32_t>(p[pos + 7]) << 24;
                    if (0 == std::memcmp(p + pos, "ANMF", 4))
                    {
                        ++frames;
                    }
                    // Chunks are padded to an even size.
                    pos += 8 + static_cast<size_t>(chunkSize) + (chunkSize & 1);
                }
                return frames > 0 ? frames : 1;
            }
        }

        ReadVideo::ReadVideo(
            const std::string& fileName,
            const std::vector<file::MemoryRead>& memory,
            const ReadOptions& options,
            const std::shared_ptr<log::System>& logSystem) :
            _fileName(fileName),
            _logSystem(logSystem),
            _options(options)
        {
            try
            {
                _avFormatContext = avformat_alloc_context();
                if (!_avFormatContext)
                {
                    throw std::runtime_error(
                        string::Format("{0}: Cannot allocate format context")
                        .arg(fileName));
                }

                if (!memory.empty())
                {
                    _avIOBufferData = AVIOBufferData(memory[0].p, memory[0].size);
                    _avIOContextBuffer =
                        static_cast<uint8_t*>(av_malloc(avIOContextBufferSize));
                    _avIOContext = avio_alloc_context(
                        _avIOContextBuffer, avIOContextBufferSize, 0,
                        &_avIOBufferData, &avIOBufferRead, nullptr,
                        &avIOBufferSeek);
                    if (!_avIOContext)
                    {
                        throw std::runtime_error(
                            string::Format("{0}: Cannot allocate I/O context")
                            .arg(fileName));
                    }

                    _avFormatContext->pb = _avIOContext;
                }

                _avFormatContext->interrupt_callback.callback = interruptCb;
                _avFormatContext->interrupt_callback.opaque   = this;

                //
                // If we are potentially reading a .webp sequence, add a format
                // specifier to it to read a sequence of frames if available.
                //
                std::string formatFileName = fileName;
                file::Path path(fileName);
                const std::string& extension = path.getExtension();
                if (string::compare(extension, ".webp",
                                    string::Compare::CaseInsensitive) &&
                    !path.getNumber().empty())
                {
                    char buf[4096];
                    const std::string& protocol = path.getProtocol();
                    const std::string& directory = path.getDirectory();
                    const std::string& baseName  = path.getBaseName();
                    const std::string& suffix    = path.getSuffix();
                    const std::string& extension = path.getExtension();
                    const int padding = path.getPadding();
                    if (padding == 0)
                    {
                        snprintf(buf, 4096, "%s%s%s%%d%s%s",
                                 protocol.c_str(),
                                 directory.c_str(),
                                 baseName.c_str(),
                                 suffix.c_str(),
                                 extension.c_str());
                    }
                    else
                    {
                        snprintf(buf, 4096, "%s%s%s%%0%dd%s%s",
                                 protocol.c_str(),
                                 directory.c_str(),
                                 baseName.c_str(),
                                 padding,
                                 suffix.c_str(),
                                 extension.c_str());
                    }
                    formatFileName = buf;
                }

                int r = avformat_open_input(
                    &_avFormatContext,
                    memory.empty() ? formatFileName.c_str() : nullptr, nullptr,
                    nullptr);
                if (r < 0)
                {
                    throw std::runtime_error(
                        string::Format("avformat_open_input {0}: {1}")
                        .arg(formatFileName)
                        .arg(getErrorLabel(r)));
                }

                r = avformat_find_stream_info(_avFormatContext, nullptr);
                if (r < 0)
                {
                    throw std::runtime_error(
                        string::Format("avformat_find_stream_info {0}: {1}")
                        .arg(fileName)
                        .arg(getErrorLabel(r)));
                }

                for (unsigned int i = 0; i < _avFormatContext->nb_streams; ++i)
                {
                    if (AVMEDIA_TYPE_VIDEO ==
                        _avFormatContext->streams[i]->codecpar->codec_type &&
                        (AV_DISPOSITION_ATTACHED_PIC &
                         _avFormatContext->streams[i]->disposition ||
                         AV_DISPOSITION_STILL_IMAGE &
                         _avFormatContext->streams[i]->disposition))
                    {
                        _useAudioOnly = true;
                    }
                    if (AVMEDIA_TYPE_VIDEO ==
                        _avFormatContext->streams[i]->codecpar->codec_type &&
                        AV_DISPOSITION_DEFAULT ==
                        _avFormatContext->streams[i]->disposition)
                    {
                        _avStream = i;
                        break;
                    }
                }
                if (-1 == _avStream)
                {
                    if (_useAudioOnly)
                    {
                        for (unsigned int i = 0; i < _avFormatContext->nb_streams;
                             ++i)
                        {
                            if (AVMEDIA_TYPE_AUDIO ==
                                _avFormatContext->streams[i]->codecpar->codec_type)
                            {
                                _avAudioStream = i;
                                break;
                            }
                        }
                    }
                    for (unsigned int i = 0; i < _avFormatContext->nb_streams; ++i)
                    {
                        if (AVMEDIA_TYPE_VIDEO ==
                            _avFormatContext->streams[i]->codecpar->codec_type)
                        {
                            _avStream = i;
                            break;
                        }
                    }
                }

                std::string timecode = getTimecodeFromDataStream(_avFormatContext);
                if (_avStream != -1)
                {
                    // Only the video stream is read: the demuxer then skips the
                    // others' data rather than handing it over to be thrown away.
                    // The timecode and the other streams' parameters are
                    // metadata, found already.
                    for (unsigned int i = 0; i < _avFormatContext->nb_streams; ++i)
                    {
                        if (static_cast<int>(i) != _avStream)
                        {
                            _avFormatContext->streams[i]->discard = AVDISCARD_ALL;
                        }
                    }

                    // av_dump_format(_avFormatContext, _avStream, fileName.c_str(),
                    // 0);
                    auto avVideoStream = _avFormatContext->streams[_avStream];
                    auto avVideoCodecParameters = avVideoStream->codecpar;
                    auto avVideoCodec =
                        avcodec_find_decoder(avVideoCodecParameters->codec_id);

                    AVDictionaryEntry* tag = nullptr;
                    unsigned trackNumber = 1; // we only support one video stream
                    while (
                        (tag = av_dict_get(
                            avVideoStream->metadata, "", tag,
                            AV_DICT_IGNORE_SUFFIX)))
                    {
                        std::string key(string::Format("Video Stream #{0}: {1}")
                                        .arg(trackNumber)
                                        .arg(tag->key));
                        _tags[key] = tag->value;
                    }

                    // If we are reading VPX, use libvpx-vp9 external lib if
                    // available so we can read an alpha channel.
                    // Also, libvpx-vp9 is much faster than ffmpeg's vp9 built-in.
                    if (!_options.hwAccel &&
                        avVideoCodecParameters->codec_id == AV_CODEC_ID_VP9)
                    {
                        auto avLibVpxCodec =
                            avcodec_find_decoder_by_name("libvpx-vp9");
                        if (avLibVpxCodec)
                        {
                            avVideoCodec = avLibVpxCodec;
                            avVideoCodecParameters->codec_id = avVideoCodec->id;
                        }
                    }

                    // avcodec_find_decoder() returns the first registered
                    // decoder for this codec ID, which for some codecs (e.g.
                    // AV1) is a software-only external library such as
                    // libdav1d rather than FFmpeg's native decoder. Such
                    // decoders never publish a hardware configuration, so
                    // when hwAccel is requested but the chosen decoder has
                    // none, look for another registered decoder for the same
                    // codec ID that does support hardware acceleration and
                    // use that one instead. Without this, _initHwAccel()
                    // finds nothing to attach to and decoding stays fully in
                    // software even though a real HW decoder is available.
                    if (_options.hwAccel && avVideoCodec &&
                        !avcodec_get_hw_config(avVideoCodec, 0))
                    {
                        const AVCodec* p = nullptr;
                        void* iter = nullptr;
                        while ((p = av_codec_iterate(&iter)))
                        {
                            if (!av_codec_is_decoder(p) ||
                                p->id != avVideoCodecParameters->codec_id ||
                                !avcodec_get_hw_config(p, 0))
                            {
                                continue;
                            }
                            const std::string msg = string::Format(
                                "Switching from decoder \"{0}\" to \"{1}\" "
                                "to allow hardware decoding.")
                                                    .arg(avVideoCodec->name ? avVideoCodec->name
                                                         : "?")
                                                    .arg(p->name ? p->name : "?");
                            LOG_STATUS(msg);
                            avVideoCodec = p;
                            avVideoCodecParameters->codec_id = avVideoCodec->id;
                            break;
                        }
                    }

                    if (!avVideoCodec)
                    {
                        const AVCodecDescriptor *desc =
                            avcodec_descriptor_get(avVideoCodecParameters->codec_id);
                        throw std::runtime_error(
                            string::Format("{0}: No video codec found - {1} {2}")
                            .arg(fileName)
                            .arg(desc->name)
                            .arg(desc->long_name ? desc->long_name : "N/A"));
                    }
                    _avCodecParameters[_avStream] = avcodec_parameters_alloc();
                    if (!_avCodecParameters[_avStream])
                    {
                        throw std::runtime_error(
                            string::Format("{0}: Cannot allocate parameters")
                            .arg(fileName));
                    }
                    r = avcodec_parameters_copy(
                        _avCodecParameters[_avStream], avVideoCodecParameters);
                    if (r < 0)
                    {
                        throw std::runtime_error(string::Format("{0}: {1}")
                                                 .arg(fileName)
                                                 .arg(getErrorLabel(r)));
                    }
                    _avVideoCodec = avVideoCodec;
                    r = _openVideoCodec(options.hwAccel);
                    if (r < 0 && _hwAccel)
                    {
                        LOG_WARNING(string::Format(
                            "Hardware decoder could not open ({0}); using software decoding.")
                            .arg(getErrorLabel(r)));
                        avcodec_free_context(&_avCodecContext[_avStream]);
                        av_buffer_unref(&_hwDeviceContext);
                        r = _openVideoCodec(false);
                    }
                    if (r < 0)
                    {
                        throw std::runtime_error(
                            string::Format("avcodec_open2 {0}: {1}")
                            .arg(fileName).arg(getErrorLabel(r)));
                    }
                    _tags["Video Decode Backend"] = _hwAccel ?
                        "Hardware (pending)" : "Software";

                    _info.size.w = _avCodecParameters[_avStream]->width;
                    _info.size.h = _avCodecParameters[_avStream]->height;

                    if (avVideoStream->sample_aspect_ratio.den > 0 &&
                        avVideoStream->sample_aspect_ratio.num > 0)
                    {
                        _info.size.pixelAspectRatio =
                            av_q2d(avVideoStream->sample_aspect_ratio);
                    }

                    _info.layout.mirror.y = true;

                    _avInputPixelFormat = static_cast<AVPixelFormat>(
                        _avCodecParameters[_avStream]->format);

                    const char* pixel_format = av_get_pix_fmt_name(_avInputPixelFormat);
                    if (pixel_format)
                        _tags["FFmpeg Pixel Format"] = pixel_format;
                    else
                        _tags["FFmpeg Pixel Format"] = "Unknown";


                    // LibVPX returns AV_PIX_FMT_YUV420P with metadata
                    // "alpha_mode" set to 1.
                    while (
                        (tag = av_dict_get(
                            avVideoStream->metadata, "", tag,
                            AV_DICT_IGNORE_SUFFIX)))
                    {
                        const std::string key(tag->key);
                        const std::string value(tag->value);
                        if (string::compare(
                                key, "alpha_mode",
                                string::Compare::CaseInsensitive))
                        {
                            if (value == "1" &&
                                _avInputPixelFormat == AV_PIX_FMT_YUV420P)
                            {
                                _avInputPixelFormat = AV_PIX_FMT_YUVA420P;
                            }
                        }
                    }

                    switch (_avInputPixelFormat)
                    {
                    case AV_PIX_FMT_BGR24:
                    case AV_PIX_FMT_RGB24:
                        _avOutputPixelFormat = AV_PIX_FMT_RGB24;
                        _info.pixelType = image::PixelType::RGB_U8;
                        break;
                    case AV_PIX_FMT_GRAY8:
                        _avOutputPixelFormat = _avInputPixelFormat;
                        _info.pixelType = image::PixelType::L_U8;
                        break;
                    case AV_PIX_FMT_BGRA:
                    case AV_PIX_FMT_RGBA:
                        _avOutputPixelFormat = AV_PIX_FMT_RGBA;
                        _info.pixelType = image::PixelType::RGBA_U8;
                        break;
                    case AV_PIX_FMT_YUVJ420P: // Deprecated format.
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB24;
                            _info.pixelType = image::PixelType::RGB_U8;
                        }
                        else
                        {
                            _fastYUV420PConversion = true;
                            _avOutputPixelFormat = _avInputPixelFormat;
                            _info.pixelType = image::PixelType::YUV_420P_U8;
                        }
                        break;
                    case AV_PIX_FMT_YUV420P:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB24;
                            _info.pixelType = image::PixelType::RGB_U8;
                        }
                        else
                        {
                            _fastYUV420PConversion = options.fastYUV420PConversion;
                            _avOutputPixelFormat = _avInputPixelFormat;
                            _info.pixelType = image::PixelType::YUV_420P_U8;
                        }
                        break;
                    case AV_PIX_FMT_YUV422P:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB24;
                            _info.pixelType = image::PixelType::RGB_U8;
                        }
                        else
                        {
                            _avOutputPixelFormat = _avInputPixelFormat;
                            _info.pixelType = image::PixelType::YUV_422P_U8;
                        }
                        break;
                    case AV_PIX_FMT_YUV444P:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB24;
                            _info.pixelType = image::PixelType::RGB_U8;
                        }
                        else
                        {
                            _avOutputPixelFormat = _avInputPixelFormat;
                            _info.pixelType = image::PixelType::YUV_444P_U8;
                        }
                        break;
                    case AV_PIX_FMT_YUV420P10BE:
                    case AV_PIX_FMT_YUV420P10LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV420P10LE;
                            _info.pixelType = image::PixelType::YUV_420P_U10;
                        }
                        break;
                    case AV_PIX_FMT_YUV420P12BE:
                    case AV_PIX_FMT_YUV420P12LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV420P12LE;
                            _info.pixelType = image::PixelType::YUV_420P_U12;
                        }
                        break;
                    case AV_PIX_FMT_YUV420P16BE:
                    case AV_PIX_FMT_YUV420P16LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV420P16LE;
                            _info.pixelType = image::PixelType::YUV_420P_U16;
                        }
                        break;
                    case AV_PIX_FMT_YUV422P10BE:
                    case AV_PIX_FMT_YUV422P10LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV422P10LE;
                            _info.pixelType = image::PixelType::YUV_422P_U10;
                        }
                        break;
                    case AV_PIX_FMT_YUV422P12BE:
                    case AV_PIX_FMT_YUV422P12LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV422P12LE;
                            _info.pixelType = image::PixelType::YUV_422P_U12;
                        }
                        break;
                    case AV_PIX_FMT_YUV422P16BE:
                    case AV_PIX_FMT_YUV422P16LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV422P16LE;
                            _info.pixelType = image::PixelType::YUV_422P_U16;
                        }
                        break;
                    case AV_PIX_FMT_YUV444P10BE:
                    case AV_PIX_FMT_YUV444P10LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV444P10LE;
                            _info.pixelType = image::PixelType::YUV_444P_U10;
                        }
                        break;
                    case AV_PIX_FMT_YUV444P12BE:
                    case AV_PIX_FMT_YUV444P12LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV444P12LE;
                            _info.pixelType = image::PixelType::YUV_444P_U12;
                        }
                        break;
                    case AV_PIX_FMT_YUV444P16BE:
                    case AV_PIX_FMT_YUV444P16LE:
                        if (options.yuvToRGBConversion)
                        {
                            _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                            _info.pixelType = image::PixelType::RGB_U16;
                        }
                        else
                        {
                            //! \todo Use the _info.layout.endian field instead of
                            //! converting endianness.
                            _avOutputPixelFormat = AV_PIX_FMT_YUV444P16LE;
                            _info.pixelType = image::PixelType::YUV_444P_U16;
                        }
                        break;
                    case AV_PIX_FMT_GBR24P:
                        _avOutputPixelFormat = AV_PIX_FMT_RGB24;
                        _info.pixelType = image::PixelType::RGB_U8;
                        break;
                    case AV_PIX_FMT_GBRP9BE:
                    case AV_PIX_FMT_GBRP9LE:
                    case AV_PIX_FMT_GBRP10BE:
                    case AV_PIX_FMT_GBRP12LE:
                    case AV_PIX_FMT_GBRP12BE:
                    case AV_PIX_FMT_GBRP10LE:
                    case AV_PIX_FMT_GBRP16BE:
                    case AV_PIX_FMT_GBRP16LE:
                        _avOutputPixelFormat = AV_PIX_FMT_RGB48;
                        _info.pixelType = image::PixelType::RGB_U16;
                        break;
                    case AV_PIX_FMT_YUVA420P:
                    case AV_PIX_FMT_YUVA422P:
                    case AV_PIX_FMT_YUVA444P:
                        _avOutputPixelFormat = AV_PIX_FMT_RGBA;
                        _info.pixelType = image::PixelType::RGBA_U8;
                        break;
                    case AV_PIX_FMT_GBRAP10BE:
                    case AV_PIX_FMT_GBRAP12LE:
                    case AV_PIX_FMT_GBRAP12BE:
                    case AV_PIX_FMT_GBRAP10LE:
                    case AV_PIX_FMT_GBRAP16BE:
                    case AV_PIX_FMT_GBRAP16LE:
                        _avOutputPixelFormat = AV_PIX_FMT_RGBA64;
                        _info.pixelType = image::PixelType::RGBA_U16;
                        break;
                    case AV_PIX_FMT_YUVA444P10BE:
                    case AV_PIX_FMT_YUVA444P10LE:
                    case AV_PIX_FMT_YUVA444P12BE:
                    case AV_PIX_FMT_YUVA444P12LE:
                    case AV_PIX_FMT_YUVA444P16BE:
                    case AV_PIX_FMT_YUVA444P16LE:
                        _avOutputPixelFormat = AV_PIX_FMT_RGBA64;
                        _info.pixelType = image::PixelType::RGBA_U16;
                        break;
                    default:
                        _avOutputPixelFormat = AV_PIX_FMT_RGB24;
                        _info.pixelType = image::PixelType::RGB_U8;
                        break;
                    }
                    if (_hwAccel && !options.yuvToRGBConversion)
                    {
                        // Hardware frames download as NV12/NV16 (8-bit) or P010/P210 (>8-bit).
                        // They are handed to the display shader as semi-planar YUV
                        // with no colour conversion -- the shader performs YUV->RGB
                        // exactly as for software-decoded YUV, so hardware and
                        // software decoding match, and the cache keeps the smaller
                        // YUV footprint. _avOutputPixelFormat doubles as the expected
                        // download format and the sws fallback target (see _copy()).
                        const AVPixFmtDescriptor* desc =
                            av_pix_fmt_desc_get(_avInputPixelFormat);
                        const bool gt8 = desc && desc->comp[0].depth > 8;
                        const bool gt10 = desc && desc->comp[0].depth > 10;
                        const bool is422 = desc && 1 == desc->log2_chroma_w && 0 == desc->log2_chroma_h;
                        const bool is444 = desc && 0 == desc->log2_chroma_w && 0 == desc->log2_chroma_h;

                        if (is444)
                        {
                            // NV24/NV42 (8-bit) and P410/P412/P416 (>8-bit) are the
                            // semi-planar 4:4:4 counterparts of NV12/P010, i.e. one
                            // luma plane plus one interleaved chroma plane at full
                            // resolution. Like the 4:2:0/4:2:2 branches above, this
                            // has no alpha plane, so YUVA444* sources are excluded
                            // in _initHwAccel() and never reach this branch.
                            _avOutputPixelFormat = gt10 ? AV_PIX_FMT_P416LE : gt8 ? AV_PIX_FMT_P410LE : AV_PIX_FMT_NV24;
                            _info.pixelType = gt8 ? image::PixelType::YUV_444SP_U16 : image::PixelType::YUV_444SP_U8;
                        }
                        else if (is422)
                        {
                            _avOutputPixelFormat = gt10 ? AV_PIX_FMT_P216LE : gt8 ? AV_PIX_FMT_P210LE : AV_PIX_FMT_NV16;
                            _info.pixelType = gt8 ? image::PixelType::YUV_422SP_U16 : image::PixelType::YUV_422SP_U8;
                        }
                        else
                        {
                            _avOutputPixelFormat = gt10 ? AV_PIX_FMT_P016LE : gt8 ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
                            _info.pixelType = gt8 ? image::PixelType::YUV_420SP_U16 : image::PixelType::YUV_420SP_U8;
                        }
                    }
                    const auto params = _avCodecParameters[_avStream];
                    if (params->color_range != AVCOL_RANGE_JPEG)
                    {
                        _info.videoLevels = image::VideoLevels::LegalRange;
                    }
                    switch (params->color_space)
                    {
                    case AVCOL_SPC_BT2020_NCL:
                    case AVCOL_SPC_BT2020_CL:
                        _info.yuvCoefficients = image::YUVCoefficients::BT2020;
                        break;
                        // Standard Dynamic Range (SDR)
                    case AVCOL_SPC_BT709:
                        _info.yuvCoefficients = image::YUVCoefficients::REC709;
                        break;

                        // Standard Definition (Optional, depending on your needs)
                    case AVCOL_SPC_SMPTE170M:
                    case AVCOL_SPC_BT470BG:
                        _info.yuvCoefficients = image::YUVCoefficients::BT601;
                        break;

                    case AVCOL_SPC_UNSPECIFIED:
                    case AVCOL_SPC_RESERVED:
                    default:
                        if (params->color_primaries == AVCOL_PRI_BT2020)
                            _info.yuvCoefficients = image::YUVCoefficients::BT2020;
                        else if (params->color_primaries == AVCOL_PRI_SMPTE170M ||
                                 params->color_primaries == AVCOL_PRI_BT470BG)
                            _info.yuvCoefficients = image::YUVCoefficients::BT601;
                        else
                            _info.yuvCoefficients = image::YUVCoefficients::REC709;
                        break;
                    }

                    image::Tags tags;
                    std::size_t sequenceSize = 0;
                    double speed = 24;

                    if (_useAudioOnly)
                    {
                        auto avAudioStream =
                            _avFormatContext->streams[_avAudioStream];
                        auto avAudioCodecParameters = avAudioStream->codecpar;
                        auto avAudioCodec =
                            avcodec_find_decoder(avAudioCodecParameters->codec_id);
                        if (!avAudioCodec)
                        {
                            throw std::runtime_error(
                                string::Format("{0}: No audio codec found")
                                .arg(fileName));
                        }

                        const size_t sampleRate =
                            avAudioCodecParameters->sample_rate;
                        int64_t sampleCount = 0;
                        if (avAudioStream->duration != AV_NOPTS_VALUE)
                        {
                            AVRational r;
                            r.num = 1;
                            r.den = sampleRate;
                            sampleCount = av_rescale_q(
                                avAudioStream->duration, avAudioStream->time_base,
                                r);
                        }
                        else if (_avFormatContext->duration != AV_NOPTS_VALUE)
                        {
                            AVRational r;
                            r.num = 1;
                            r.den = sampleRate;
                            sampleCount = av_rescale_q(
                                _avFormatContext->duration, av_get_time_base_q(),
                                r);
                        }

                        OTIO_NS::RationalTime timeReference = time::invalidTime;
                        AVDictionaryEntry* tag = nullptr;
                        while (
                            (tag = av_dict_get(
                                _avFormatContext->metadata, "", tag,
                                AV_DICT_IGNORE_SUFFIX)))
                        {
                            const std::string key(tag->key);
                            const std::string value(tag->value);
                            tags[key] = value;
                            if (string::compare(
                                    key, "time_reference",
                                    string::Compare::CaseInsensitive))
                            {
                                timeReference = OTIO_NS::RationalTime(
                                    std::atoi(value.c_str()), sampleRate);
                            }
                        }

                        OTIO_NS::RationalTime startTime(0.0, sampleRate);
                        if (!timeReference.is_invalid_time())
                        {
                            startTime = timeReference;
                        }
                        _timeRange = OTIO_NS::TimeRange(
                            startTime.rescaled_to(60.0),
                            OTIO_NS::RationalTime(sampleCount, sampleRate)
                            .rescaled_to(60.0));
                    }
                    else
                    {
                        _avSpeed = avVideoStream->r_frame_rate;
                        // Use avg_frame_rate if set
                        if (avVideoStream->avg_frame_rate.num != 0 &&
                            avVideoStream->avg_frame_rate.den != 0)
                            _avSpeed = avVideoStream->avg_frame_rate;

                        if (_avSpeed.num == 1000)
                        {
                            LOG_WARNING("Movie has variable frame rate.  "
                                        "This is not supported.");
                            _avSpeed.num = 12;
                        }

                        speed = av_q2d(_avSpeed);

                        // Some movies can return a rounding error in speed
                        // calculation
                        if (!is_valid_timecode_rate(speed))
                        {
                            speed = round(speed * 1000.F) / 1000.F;
                        }

                        if (avVideoStream->nb_frames > 0)
                        {
                            sequenceSize = avVideoStream->nb_frames;
                        }
                        else if (avVideoStream->duration != AV_NOPTS_VALUE)
                        {
                            sequenceSize = av_rescale_q(
                                avVideoStream->duration, avVideoStream->time_base,
                                swap(_avSpeed));
                        }
                        else if (_avFormatContext->duration != AV_NOPTS_VALUE)
                        {
                            sequenceSize = av_rescale_q(
                                _avFormatContext->duration, av_get_time_base_q(),
                                swap(_avSpeed));
                        }
                        else
                        {
                            // WebP, still or animated, says neither its
                            // length nor how many frames it has, and its
                            // demuxer cannot be read through and sent back.
                            // The frames are counted from the file's chunks
                            // instead, from the buffer when the data comes
                            // from memory, else from the file.
                            if (_avFormatContext->iformat &&
                                (std::string("webp_anim") ==
                                     _avFormatContext->iformat->name ||
                                 std::string("webp_pipe") ==
                                     _avFormatContext->iformat->name))
                            {
                                if (!memory.empty())
                                {
                                    sequenceSize = countWebPFrames(
                                        memory[0].p, memory[0].size);
                                }
                                else
                                {
                                    std::ifstream file(
                                        fileName, std::ios::binary);
                                    const std::vector<uint8_t> data(
                                        (std::istreambuf_iterator<char>(file)),
                                        std::istreambuf_iterator<char>());
                                    sequenceSize = countWebPFrames(
                                        data.data(), data.size());
                                }
                            }

                            // If all fails, assume a single frame
                            if (0 == sequenceSize)
                                sequenceSize = 1;
                        }

                        while (
                            (tag = av_dict_get(
                                _avFormatContext->metadata, "", tag,
                                AV_DICT_IGNORE_SUFFIX)))
                        {
                            const std::string key(tag->key);
                            const std::string value(tag->value);
                            tags[key] = value;
                            if (string::compare(
                                    key, "timecode",
                                    string::Compare::CaseInsensitive))
                            {
                                timecode = value;
                            }
                        }

                        OTIO_NS::RationalTime startTime(0.0, speed);
                        if (!timecode.empty())
                        {
                            opentime::ErrorStatus errorStatus;
                            const OTIO_NS::RationalTime time =
                                OTIO_NS::RationalTime::from_timecode(
                                    timecode, speed, &errorStatus);
                            if (!opentime::is_error(errorStatus))
                            {
                                startTime = time.floor();
                            }
                        }
                        _timeRange = OTIO_NS::TimeRange(
                            startTime, OTIO_NS::RationalTime(sequenceSize, speed));
                    }

                    for (const auto& i : tags)
                    {
                        _tags[i.first] = i.second;
                    }
                    _rotation = _getRotation(avVideoStream);
                    {
                        std::stringstream ss;
                        ss << std::fixed;
                        ss << _rotation;
                        _tags["Video Rotation"] = ss.str();
                    }
                    {
                        std::stringstream ss;
                        ss << _info.size.w << " " << _info.size.h;
                        _tags["Video Resolution"] = ss.str();
                    }
                    {
                        std::stringstream ss;
                        ss.precision(2);
                        ss << std::fixed;
                        ss << _info.size.pixelAspectRatio;
                        _tags["Video Pixel Aspect Ratio"] = ss.str();
                    }
                    {
                        std::stringstream ss;
                        ss << _info.pixelType;
                        _tags["Video Pixel Type"] = ss.str();
                    }
                    {
                        _tags["Video Codec"] =
                            avcodec_get_name(_avCodecContext[_avStream]->codec_id);
                    }
                    {
                        _tags["Video Color Primaries"] =
                            av_color_primaries_name(params->color_primaries);

                    }
                    {
                        _avColorTRC = params->color_trc;
                        _tags["Video Color TRC"] =
                            av_color_transfer_name(params->color_trc);
                    }
                    {
                        _tags["Video Color Space"] =
                            av_color_space_name(params->color_space);
                    }
                    {
                        std::stringstream ss;
                        ss << _info.videoLevels;
                        _tags["Video Levels"] = ss.str();
                    }
                    {
                        std::stringstream ss;
                        ss << _timeRange.start_time().to_timecode();
                        _tags["Video Start Time"] = ss.str();
                    }
                    {
                        std::stringstream ss;
                        ss << _timeRange.duration().to_timecode();
                        _tags["Video Duration"] = ss.str();
                    }
                    {
                        std::stringstream ss;
                        ss.precision(2);
                        ss << std::fixed;
                        ss << _timeRange.start_time().rate() << " FPS";
                        _tags["Video Speed"] = ss.str();
                    }

                    toHDRData(avVideoStream, _hdr);
                    _hdr.eotf = toEOTF(_avColorTRC);
                    setPrimariesFromAVColorPrimaries(params->color_primaries,
                                                     _hdr);
                }
            }
            catch (...)
            {
                _close();
                throw;
            }
        }

        int ReadVideo::_openVideoCodec(bool hardware)
        {
            _hwAccel = false;
            _hwPixelFormat = AV_PIX_FMT_NONE;
            auto& context = _avCodecContext[_avStream];
            context = avcodec_alloc_context3(_avVideoCodec);
            if (!context)
                return AVERROR(ENOMEM);
            int r = avcodec_parameters_to_context(context, _avCodecParameters[_avStream]);
            if (r < 0)
                return r;
            context->thread_count = _options.threadCount;
            const auto descriptor = avcodec_descriptor_get(_avVideoCodec->id);
            const bool intraOnly = descriptor && (descriptor->props & AV_CODEC_PROP_INTRA_ONLY);
            const bool sliceThreads = _avVideoCodec->capabilities & AV_CODEC_CAP_SLICE_THREADS;
            context->thread_type = intraOnly && sliceThreads ? FF_THREAD_SLICE : FF_THREAD_FRAME;
            if (hardware)
                _initHwAccel(_avVideoCodec);
            return avcodec_open2(context, _avVideoCodec, nullptr);
        }

        bool ReadVideo::_fallbackToSoftware(
            int error, const OTIO_NS::RationalTime& targetTime)
        {
            if (!_hwAccel)
                return false;
            LOG_WARNING(string::Format(
                "Hardware decoding failed ({0}); retrying with software decoding: \"{1}\"")
                .arg(getErrorLabel(error)).arg(_fileName));
            avcodec_free_context(&_avCodecContext[_avStream]);
            av_buffer_unref(&_hwDeviceContext);
            const int r = _openVideoCodec(false);
            if (r < 0)
                throw std::runtime_error(getErrorLabel(r));
            av_frame_unref(_avFrame);
            av_frame_unref(_swFrame);
            // Preserve the advertised output layout, but restart decoding at
            // a keyframe so inter-frame references are rebuilt in software.
            seek(targetTime);
            return true;
        }

        ReadVideo::~ReadVideo()
        {
            _close();
        }

        void ReadVideo::_close()
        {
            if (_swsContext)
            {
                sws_freeContext(_swsContext);
                _swsContext = nullptr;
            }
            if (_avFrame2)
            {
                av_frame_free(&_avFrame2);
            }
            if (_avFrame)
            {
                av_frame_free(&_avFrame);
            }
            if (_swFrame)
            {
                av_frame_free(&_swFrame);
            }
            for (auto i : _avCodecContext)
            {
                avcodec_free_context(&i.second);
            }
            for (auto i : _avCodecParameters)
            {
                avcodec_parameters_free(&i.second);
            }
            if (_avFormatContext)
            {
                avformat_close_input(&_avFormatContext);
            }
            if (_avIOContext)
            {
                avio_context_free(&_avIOContext);
            }
            if (_hwDeviceContext)
            {
                av_buffer_unref(&_hwDeviceContext);
            }
        }

        bool ReadVideo::isValid() const
        {
            return _avStream != -1;
        }

        const image::Info& ReadVideo::getInfo() const
        {
            return _info;
        }

        const OTIO_NS::TimeRange& ReadVideo::getTimeRange() const
        {
            return _timeRange;
        }

        const image::Tags& ReadVideo::getTags() const
        {
            return _tags;
        }

        namespace
        {
            bool canCopy(
                AVPixelFormat in, AVPixelFormat out, bool fastYUV420PConversion)
            {
                return in == out &&
                    (AV_PIX_FMT_RGB24 == in || AV_PIX_FMT_GRAY8 == in ||
                     AV_PIX_FMT_RGBA == in ||
                     ((AV_PIX_FMT_YUV420P == in ||
                       AV_PIX_FMT_YUVJ420P == in) &&
                      fastYUV420PConversion) ||
                     AV_PIX_FMT_YUV422P == in ||
                     AV_PIX_FMT_YUV444P == in ||
                     AV_PIX_FMT_YUV420P10LE == in ||
                     AV_PIX_FMT_YUV422P10LE == in ||
                     AV_PIX_FMT_YUV444P10LE == in ||
                     AV_PIX_FMT_YUV420P12LE == in ||
                     AV_PIX_FMT_YUV422P12LE == in ||
                     AV_PIX_FMT_YUV444P12LE == in ||
                     AV_PIX_FMT_YUV420P16LE == in ||
                     AV_PIX_FMT_YUV422P16LE == in ||
                     AV_PIX_FMT_YUV444P16LE == in );
            }
        } // namespace

        AVPixelFormat ReadVideo::_getHwFormat(
            AVCodecContext* context,
            const AVPixelFormat* formats)
        {
            auto self = static_cast<ReadVideo*>(context->opaque);
            for (const AVPixelFormat* p = formats; *p != AV_PIX_FMT_NONE; ++p)
            {
                if (*p == self->_hwPixelFormat)
                {
                    return *p;
                }
            }
            // The hardware format was not offered for this stream; let the decoder
            // fall back to a software format. _decode() detects this per frame (the
            // frame format will not match _hwPixelFormat, so no download happens)
            // and _copy() builds the scaler from whatever format actually arrives.
            for (auto p = formats; *p != AV_PIX_FMT_NONE; ++p)
            {
                const auto desc = av_pix_fmt_desc_get(*p);
                if (desc && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL))
                    return *p;
            }
            return AV_PIX_FMT_NONE;
        }

        namespace
        {
#if defined(__APPLE__)
            //! Whether this machine has a hardware decoder for a codec.
            //!
            //! VideoToolbox does not refuse a codec it has no hardware for:
            //! it decodes in software and hands the frames back the same
            //! way, which is slower than FFmpeg's own decoder on every core
            //! -- an Intel Mac without an HEVC decoder played 1080p at two
            //! thirds speed through it. A codec not listed here is not
            //! asked about, and is left to VideoToolbox as before.
            bool hasVideoToolboxDecoder(AVCodecID id)
            {
                CMVideoCodecType type = 0;
                switch (id)
                {
                case AV_CODEC_ID_H264: type = kCMVideoCodecType_H264; break;
                case AV_CODEC_ID_HEVC: type = kCMVideoCodecType_HEVC; break;
                // The four character codes themselves, since the names for
                // these are newer than the oldest system supported.
                case AV_CODEC_ID_VP9: type = 'vp09'; break;
                case AV_CODEC_ID_AV1: type = 'av01'; break;
                default: return true;
                }
                return VTIsHardwareDecodeSupported(type);
            }
#endif // __APPLE__
        }


        void ReadVideo::_initHwAccel(const AVCodec* codec)
        {
            // The hardware path outputs 4:2:0/4:2:2/4:4:4 NV12/NV16/NV24/P010/
            // P210/P410 with limited-range YUV colour handling. For sources it
            // would not reproduce faithfully -- full-range, chroma subsampling
            // other than 4:2:0/4:2:2/4:4:4, or an alpha channel (none of the
            // semi-planar download formats carry an alpha plane) -- stay on
            // the software decoder so hardware decoding is always a faithful
            // match (it silently falls back rather than altering the image).
            const AVPixelFormat inputFormat =
                static_cast<AVPixelFormat>(_avCodecParameters[_avStream]->format);
            const AVPixFmtDescriptor* inputDesc = av_pix_fmt_desc_get(inputFormat);
            const bool is420 = inputDesc &&
                               1 == inputDesc->log2_chroma_w && 1 == inputDesc->log2_chroma_h;
            const bool is422 = inputDesc &&
                               1 == inputDesc->log2_chroma_w && 0 == inputDesc->log2_chroma_h;
            const bool is444 = inputDesc &&
                               0 == inputDesc->log2_chroma_w && 0 == inputDesc->log2_chroma_h;
            const bool hasAlpha = inputDesc &&
                                  (inputDesc->flags & AV_PIX_FMT_FLAG_ALPHA);
            const int depth = inputDesc ? inputDesc->comp[0].depth : 0;

            if (AVCOL_RANGE_JPEG == _avCodecParameters[_avStream]->color_range)
            {
                std::string msg =
                    string::Format("Hardware decoding skipped for a full-range source; using software decoding: \"{0}\"").arg(_fileName);
                LOG_WARNING(msg);
                return;
            }
            if (!is420 && !is422 && !is444)
            {
                std::string msg =
                    string::Format("Hardware decoding skipped for a non-4:2:0/non-4:2:2/non-4:4:4 source; using software decoding: \"{0}\"").arg(_fileName);
                LOG_WARNING(msg);
                return;
            }
#if defined(__APPLE__)
            if (!hasVideoToolboxDecoder(codec->id))
            {
                std::string msg = string::Format("This machine has no hardware decoder for the codec \"{0}\"; using software decoding").
                                  arg(codec->name ? codec->name : "?");
                LOG_WARNING(msg);
                return;
            }
#endif // __APPLE__
            if (hasAlpha)
            {
                // e.g. ProRes 4444/4444 XQ (YUVA444P*). Vulkan hwaccel decode
                // may well produce an alpha-bearing frame, but there is no
                // semi-planar (NV/P-series) download format that carries an
                // alpha plane, and this pipeline has no alpha-aware hardware
                // path, so fall back to software decoding rather than
                // silently dropping the alpha channel.
                std::string msg =
                    string::Format("Hardware decoding skipped for a source with an alpha channel; using software decoding: \"{0}\"").arg(_fileName);
                LOG_WARNING(msg);
                return;
            }
            if (depth != 8 && depth != 10 && depth != 12 && depth != 16)
            {
                std::string msg = string::Format(
                    "Hardware decoding skipped for a {0}-bit source (only 8/10/12/16-bit "
                    "supported); using software decoding: \"{1}\"")
                                  .arg(depth).arg(_fileName);
                LOG_WARNING(msg);
                return;
            }

            // Try each candidate device type in order, using the first one
            // that both offers a hardware configuration for this codec and
            // successfully creates a device. If all candidates fail, stay
            // on the software decoding path.
            enum AVHWDeviceType type = AV_HWDEVICE_TYPE_NONE;
            while ((type = av_hwdevice_iterate_types(type)) !=
                   AV_HWDEVICE_TYPE_NONE)
            {
                std::string name = av_hwdevice_get_type_name(type);
                if (!_options.hwDriver.empty())
                {
                    if (name != _options.hwDriver)
                        continue;
                }

                // Find a hardware configuration for this codec and device type.
                AVPixelFormat hwFormat = AV_PIX_FMT_NONE;
                for (int i = 0; ; ++i)
                {
                    const AVCodecHWConfig* config = avcodec_get_hw_config(codec, i);
                    if (!config)
                    {
                        break;
                    }
                    if ((config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) &&
                        config->device_type == type)
                    {
                        hwFormat = config->pix_fmt;
                        break;
                    }
                }
                if (AV_PIX_FMT_NONE == hwFormat)
                {
                    // This codec has no hardware support for this device
                    // type; try the next candidate.
                    std::string msg = string::Format(
                        "Hardware decoding ({0}) is not available for the codec \"{1}\"; trying next backend").
                                      arg(av_hwdevice_get_type_name(type)).
                                      arg(codec->name ? codec->name : "?");
                    LOG_INFO(msg);
                    continue;
                }
                // Create the hardware device. On failure, try the next candidate.
                AVBufferRef* device = nullptr;
                if (av_hwdevice_ctx_create(&device, type, nullptr, nullptr, 0) < 0)
                {
                    std::string msg = string::Format(
                        "Cannot create a hardware decoding device ({0}); trying next backend").
                                      arg(av_hwdevice_get_type_name(type));
                    LOG_WARNING(msg);
                    continue;
                }
                _hwDeviceContext = device;
                _hwPixelFormat = hwFormat;
                _hwAccel = true;
                _avCodecContext[_avStream]->hw_device_ctx = av_buffer_ref(_hwDeviceContext);
                _avCodecContext[_avStream]->opaque = this;
                _avCodecContext[_avStream]->get_format = _getHwFormat;


                std::string msg = string::Format("Hardware decoding enabled ({0}) for the codec \"{1}\"").
                                  arg(av_hwdevice_get_type_name(type)).
                                  arg(codec->name ? codec->name : "?");
                LOG_STATUS(msg);
                return;
            }

            // None of the candidate device types worked; stay on the
            // software decoding path.
            std::string msg = string::Format(
                "Hardware decoding is not available for the codec \"{0}\"; using software decoding").
                              arg(codec->name ? codec->name : "?");
            LOG_WARNING(msg);
        }

        void ReadVideo::start()
        {
            if (_avStream != -1)
            {
                _avFrame = av_frame_alloc();
                _avFrame2 = av_frame_alloc();
                _swFrame = av_frame_alloc();
                if (!_avFrame || !_avFrame2 || !_swFrame)
                    throw std::runtime_error(getErrorLabel(AVERROR(ENOMEM)));
                // Defer conversion until the actual software/download format
                // is known. It may change when hardware decoding falls back.
            }
        }

        bool ReadVideo::canDecodeForward(
            const OTIO_NS::RationalTime& target,
            const OTIO_NS::RationalTime& current) const
        {
            // Nothing sensible to continue from.
            if (-1 == _avStream || _useAudioOnly || _singleImage || _eof ||
                !_buffer.empty())
            {
                return false;
            }

            const auto context = _avCodecContext.find(_avStream);
            if (context == _avCodecContext.end() || !context->second)
            {
                return false;
            }

            // Intra-only codecs: every frame is a keyframe, so a seek lands
            // exactly on the target, while decoding forward would fully
            // decode every frame being skipped.
            const AVCodecDescriptor* descriptor =
                avcodec_descriptor_get(context->second->codec_id);
            if (descriptor && (descriptor->props & AV_CODEC_PROP_INTRA_ONLY))
            {
                return false;
            }

            const double rate = _timeRange.duration().rate();
            const double delta =
                (target.rescaled_to(rate) - current.rescaled_to(rate)).value();

            // Floor at 2 frames so we never seek for a single-frame hop.
            // Cap at the configured seconds so long GOPs still prefer a seek
            // when the jump is large.
            const double maxFrames = std::max(2.0, rate * kMaxForwardSkipSeconds);
            return delta > 0.0 && delta <= maxFrames;
            return delta > 0.0 &&
                   delta <= std::max(2.0, rate * kMaxForwardSkipSeconds);
        }

        void ReadVideo::seek(const OTIO_NS::RationalTime& time)
        {
            if (_avStream != -1 && !_useAudioOnly)
            {
                avcodec_flush_buffers(_avCodecContext[_avStream]);

                if (av_seek_frame(
                        _avFormatContext, _avStream,
                        av_rescale_q(
                            time.value() - _timeRange.start_time().value(),
                            swap(_avSpeed),
                            _avFormatContext->streams[_avStream]->time_base),
                        AVSEEK_FLAG_BACKWARD) < 0)
                {
                    //! \todo How should this be handled?
                }
            }

            _buffer.clear();
            _eof = false;
        }

        bool ReadVideo::process(
            const bool backwards, const OTIO_NS::RationalTime& targetTime,
            OTIO_NS::RationalTime& currentTime)
        {
            bool out = false;
            if (_avStream != -1 && _buffer.size() < _options.videoBufferSize)
            {
                Packet packet;
                int decoding = 0;
                while (0 == decoding)
                {
                    if (!_eof)
                    {
                        decoding = av_read_frame(_avFormatContext, packet.p);
                        if (AVERROR_EOF == decoding)
                        {
                            _eof = true;
                            decoding = 0;
                        }
                        else if (decoding < 0)
                        {
                            std::string msg = string::Format("av_read_frame failed with {0}")
                                              .arg(decoding);
                            LOG_ERROR(msg);
                            break;
                        }
                    }
                    if ((_eof && _avStream != -1) ||
                        (_avStream == packet.p->stream_index))
                    {
                        decoding = avcodec_send_packet(
                            _avCodecContext[_avStream],
                            _eof ? nullptr : packet.p);
                        if (AVERROR_EOF == decoding)
                        {
                            decoding = 0;
                        }
                        else if (decoding < 0)
                        {
                            if (decoding != AVERROR(EAGAIN) &&
                                _fallbackToSoftware(decoding, targetTime))
                            {
                                av_packet_unref(packet.p);
                                decoding = 0;
                                continue;
                            }
                            // \@bug: We failed decoding this frame.
                            //        Try seeking which may fix it.
                            if (targetTime.value() == currentTime.value())
                                seek(targetTime);
                        }
                        decoding = _decode(backwards, targetTime, currentTime);
                        if (AVERROR(EAGAIN) == decoding)
                        {
                            decoding = 0;
                        }
                        else if (AVERROR_EOF == decoding)
                        {
                            break;
                        }
                        else if (decoding < 0)
                        {
                            if (_fallbackToSoftware(decoding, targetTime))
                            {
                                av_packet_unref(packet.p);
                                decoding = 0;
                                continue;
                            }
                            std::string err = string::Format("Decoding failed "
                                                             "for "
                                                             "currentTime={0} "
                                                             "targetTime={1}")
                                              .arg(currentTime)
                                              .arg(targetTime);
                            LOG_ERROR(err);
                            break;
                        }
                        else if (1 == decoding)
                        {
                            out = true;
                            break;
                        }
                    }
                    if (packet.p->buf)
                    {
                        av_packet_unref(packet.p);
                    }
                }
                if (packet.p->buf)
                {
                    av_packet_unref(packet.p);
                }
                // std::cout << "video buffer size: " << _buffer.size() <<
                // std::endl;
            }
            return out;
        }

        bool ReadVideo::isBufferEmpty() const
        {
            return _buffer.empty();
        }

        std::shared_ptr<image::Image> ReadVideo::popBuffer()
        {
            std::shared_ptr<image::Image> out;
            if (!_buffer.empty())
            {
                out = _buffer.front();
                _buffer.pop_front();
            }
            return out;
        }

        int ReadVideo::_decode(
            const bool backwards, const OTIO_NS::RationalTime& targetTime,
            OTIO_NS::RationalTime& currentTime)
        {
            int out = 0;
            if (_singleImage && _singleImage->isValid())
            {
                currentTime = targetTime;
                _buffer.push_back(_singleImage);
                out = 1;
                return out;
            }

            while (0 == out)
            {
                out =
                    avcodec_receive_frame(_avCodecContext[_avStream], _avFrame);
                if (out < 0)
                {
                    return out;
                }
                // Work out the frame's time, and whether it is wanted, before
                // touching its pixels. After a seek the decoder runs forward
                // from the previous keyframe, and every frame before the
                // target is discarded: a hardware surface downloaded for one
                // of those is a GPU to CPU transfer thrown away.
                const int64_t timestamp = _avFrame->pts != AV_NOPTS_VALUE
                                          ? _avFrame->pts
                                          : _avFrame->pkt_dts;
                // std::cout << "video timestamp: " << timestamp << std::endl;
                const auto& avVideoStream =
                    _avFormatContext->streams[_avStream];

                const OTIO_NS::RationalTime time(
                    _timeRange.start_time().value() +
                    av_rescale_q(
                        timestamp, avVideoStream->time_base,
                        swap(_avSpeed)),
                    _timeRange.duration().rate());

                const bool wanted = time >= targetTime || backwards ||
                                    (_avFrame->duration == 0 && _useAudioOnly);

                AVFrame* frame = _avFrame;
                // A frame that will be discarded is never downloaded, and
                // none of the hardware bookkeeping below applies to it.
                const bool hardware = wanted && _hwAccel &&
                                      _avFrame->format == _hwPixelFormat;
                if (hardware)
                {
                    // Download the hardware surface to a CPU frame.
                    av_frame_unref(_swFrame);
                    int r = av_hwframe_transfer_data(_swFrame, _avFrame, 0);
                    if (r < 0)
                        return r;
                    r = av_frame_copy_props(_swFrame, _avFrame);
                    if (r < 0)
                        return r;
                    frame = _swFrame;
                    const auto source = av_pix_fmt_desc_get(
                        static_cast<AVPixelFormat>(_avCodecParameters[_avStream]->format));
                    const auto downloaded = av_pix_fmt_desc_get(
                        static_cast<AVPixelFormat>(frame->format));
                    if (!downloaded || !sws_isSupportedInput(static_cast<AVPixelFormat>(frame->format)) ||
                        (source &&
                         (((source->flags & AV_PIX_FMT_FLAG_ALPHA) &&
                           !(downloaded->flags & AV_PIX_FMT_FLAG_ALPHA)) ||
                          downloaded->comp[0].depth < source->comp[0].depth ||
                          downloaded->log2_chroma_w > source->log2_chroma_w ||
                          downloaded->log2_chroma_h > source->log2_chroma_h)))
                        return AVERROR(ENOSYS);
                }
                std::string backend = "Software";
                if (hardware)
                {
                    const auto device = reinterpret_cast<AVHWDeviceContext*>(_hwDeviceContext->data);
                    backend = device->type == AV_HWDEVICE_TYPE_VIDEOTOOLBOX ?
                              "VideoToolbox" : av_hwdevice_get_type_name(device->type);
                    av_frame_copy_props(_swFrame, _avFrame);
                    frame = _swFrame;
                    if (!_hwLogged)
                    {
                        // Confirms frames are really decoding on the hardware, as
                        // opposed to the device being attached but the decoder
                        // having fallen back to software (see _getHwFormat()).
                        std::string msg = string::Format("Hardware decoding is active: \"{0}\"").arg(_fileName);
                        LOG_STATUS(msg);
                        _hwLogged = true;
                    }
                    if (_tags["Video Decode Backend"] != backend)
                    {
                        _tags["Video Decode Backend"] = backend;
                        LOG_STATUS(string::Format("{0}: {1} decoding ({2}).")
                                   .arg(_fileName).arg(backend).arg(avcodec_get_name(_avVideoCodec->id)));
                    }
                    const auto format = av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame->format));
                    _tags["FFmpeg Pixel Format"] = format ? format : "Unknown";
                }
                if (wanted)
                {
                    // Use actual time of frame when possible, except when
                    // going backwards.
                    if (backwards && time >= targetTime)
                        currentTime = targetTime;
                    else
                        currentTime = time;

                    std::shared_ptr<image::Image> image;

                    auto tags = _tags;

                    io::addOtioTags(tags, _fileName, time);

                    // Clone to safely hold this frame's buffer data.
                    AVFrame* cloned = av_frame_alloc();
                    if (!cloned)
                        return AVERROR(ENOMEM);
                    cloned->format = frame->format;
                    cloned->width = frame->width;
                    cloned->height = frame->height;
                    const auto format = static_cast<AVPixelFormat>(frame->format);
                    const int size = av_image_get_buffer_size(
                        format, frame->width, frame->height, 64);
                    if (size < 0 ||
                        !(cloned->buf[0] = getFrameBuffer(size + AV_INPUT_BUFFER_PADDING_SIZE)) ||
                        av_image_fill_arrays(
                            cloned->data,
                            cloned->linesize,
                            cloned->buf[0]->data,
                            format, frame->width,
                            frame->height, 64) < 0 ||
                        av_frame_copy(cloned, frame) < 0 ||
                        av_frame_copy_props(cloned, frame) < 0)
                    {
                        av_frame_free(&cloned);
                        return AVERROR(ENOMEM);
                    }

                    // Initialize a safe AVFrame shared_ptr to hold to the
                    // AVFrame data.
                    std::shared_ptr<AVFrame> safeFrame(cloned, [](AVFrame* f)
                        {
                            av_frame_free(&f);
                        });

                    _copy(image, safeFrame);

                    AVDictionaryEntry* tag = nullptr;
                    while (
                        (tag = av_dict_get(
                            avVideoStream->metadata, "", tag,
                            AV_DICT_IGNORE_SUFFIX)))
                    {
                        std::string key(string::Format("Video Stream #{0}: {1}")
                                        .arg(_avStream)
                                        .arg(tag->key));
                        tags[key] = tag->value;
                    }
                    while (
                        (tag = av_dict_get(
                            frame->metadata, "", tag,
                            AV_DICT_IGNORE_SUFFIX)))
                    {
                        tags[tag->key] = tag->value;
                    }

                    _hdr.eotf = toEOTF(frame->color_trc);
                    setPrimariesFromAVColorPrimaries(frame->color_primaries,
                                                     _hdr);
                    if (image::isHDR(_hdr))
                    {
                        toHDRData(frame, _hdr);
                        image->setHDR(_hdr);
                    }
                    image->setTags(tags);

                    _buffer.push_back(image);
                    out = 1;

                    if (_useAudioOnly && _avFrame->duration == 0)
                    {
                        _singleImage = image;
                        currentTime = targetTime;
                    }
                    break;
                }

                // Prepare for next decode
                av_frame_unref(_avFrame);
            }
            return out;
        }

        void ReadVideo::_copy(std::shared_ptr<image::Image>& image,
                              std::shared_ptr<AVFrame> avFrame)
        {
            // Check if avFrame changed image size (can happen when reading a
            // sequence of .webp)
            if (avFrame->width != _info.size.w &&
                avFrame->width > 0)
                _info.size.w = avFrame->width;

            if (avFrame->height != _info.size.h &&
                avFrame->height > 0)
                _info.size.h = avFrame->height;


            const std::size_t w = _info.size.w;
            const std::size_t h = _info.size.h;

            const auto pixelFormat = static_cast<AVPixelFormat>(avFrame->format);
            if (!canCopy(pixelFormat, _avOutputPixelFormat, _fastYUV420PConversion) &&
                (!_swsContext || pixelFormat != _avInputPixelFormat ||
                 _swsWidth != avFrame->width || _swsHeight != avFrame->height ||
                 _swsColorSpace != avFrame->colorspace ||
                 _swsColorRange != avFrame->color_range))
            {
                _avInputPixelFormat = pixelFormat;
                _initSws(avFrame.get());
            }
            _avInputPixelFormat = pixelFormat;

            const auto outputDesc = av_pix_fmt_desc_get(_avOutputPixelFormat);
            if (pixelFormat == _avOutputPixelFormat && outputDesc &&
                (outputDesc->flags & AV_PIX_FMT_FLAG_PLANAR) &&
                !(outputDesc->flags & AV_PIX_FMT_FLAG_RGB) &&
                (canCopy(pixelFormat, _avOutputPixelFormat, _fastYUV420PConversion) ||
                 outputDesc->comp[1].plane == outputDesc->comp[2].plane))
            {
                // Path 1.
                const uint8_t* planes[3] = {avFrame->data[0], avFrame->data[1], avFrame->data[2]};
                image = image::Image::create(_info, avFrame, planes, avFrame->linesize);
                return;
            }

            uint8_t* data;
            if (canCopy(
                    _avInputPixelFormat, _avOutputPixelFormat,
                    _fastYUV420PConversion))
            {
                // Path 2.
                const uint8_t* const data0 = avFrame->data[0];
                const int linesize0 = avFrame->linesize[0];
                switch (_avInputPixelFormat)
                {
                case AV_PIX_FMT_RGB24:
                    image = image::Image::create(_info);
                    data = image->getData();
                    for (std::size_t i = 0; i < h; ++i)
                    {
                        std::memcpy(
                            data + w * 3 * i, data0 + linesize0 * i, w * 3);
                    }
                    break;
                case AV_PIX_FMT_GRAY8:
                    image = image::Image::create(_info);
                    data = image->getData();
                    for (std::size_t i = 0; i < h; ++i)
                    {
                        std::memcpy(data + w * i, data0 + linesize0 * i, w);
                    }
                    break;
                case AV_PIX_FMT_RGBA:
                    image = image::Image::create(_info);
                    data = image->getData();
                    for (std::size_t i = 0; i < h; ++i)
                    {
                        std::memcpy(
                            data + w * 4 * i, data0 + linesize0 * i, w * 4);
                    }
                    break;
                default:
                    break;
                }
            }
            else
            {
                const auto desc = av_pix_fmt_desc_get(_avOutputPixelFormat);
                const bool planar = desc && desc->nb_components == 3 &&
                    (desc->flags & AV_PIX_FMT_FLAG_PLANAR) &&
                    !(desc->flags & AV_PIX_FMT_FLAG_RGB);
                std::shared_ptr<AVFrame> converted;
                AVFrame* destination = _avFrame2;
                if (planar)
                {
                    // Path 3.
                    converted = std::shared_ptr<AVFrame>(
                        av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
                    if (!converted)
                        throw std::runtime_error(getErrorLabel(AVERROR(ENOMEM)));
                    converted->format = _avOutputPixelFormat;
                    converted->width = w;
                    converted->height = h;
                    const int r = av_frame_get_buffer(converted.get(), 32);
                    if (r < 0)
                        throw std::runtime_error(getErrorLabel(r));
                    destination = converted.get();
                }
                else
                {
                    // Path 4.
                    image = image::Image::create(_info);
                    data = image->getData();
                    av_image_fill_arrays(
                        destination->data, destination->linesize, data,
                        _avOutputPixelFormat, w, h, 1);
                }

                // Path 5.
                const int r = sws_scale(
                    _swsContext, (uint8_t const* const*)avFrame->data,
                    avFrame->linesize, 0,
                    avFrame->height, destination->data,
                    destination->linesize);
                if (r < 0)
                    throw std::runtime_error(getErrorLabel(r));
                if (planar)
                {
                    // Preserve plane ownership and strides for both planar
                    // and semi-planar renderer layouts.
                    const uint8_t* planes[3] = {
                        destination->data[0], destination->data[1], destination->data[2]};
                    image = image::Image::create(
                        _info, converted, planes, destination->linesize);
                }
            }
        }

        void ReadVideo::_initSws(const AVFrame* frame)
        {
            if (_swsContext)
                sws_freeContext(_swsContext);
            _swsContext = nullptr;
            const int width = frame->width;
            const int height = frame->height;
            const auto params = _avCodecParameters[_avStream];
            const auto colorSpace = frame->colorspace == AVCOL_SPC_UNSPECIFIED ?
                params->color_space : frame->colorspace;
            const auto colorRange = frame->color_range == AVCOL_RANGE_UNSPECIFIED ?
                params->color_range : frame->color_range;
            int r;
            r = sws_isSupportedInput(_avInputPixelFormat);
            if (r == 0)
            {
                throw std::runtime_error(
                    string::Format("{0}: Unsuported pixel input format")
                        .arg(_fileName));
            }
            r = sws_isSupportedOutput(_avOutputPixelFormat);
            if (r == 0)
            {
                throw std::runtime_error(
                    string::Format(
                        "{0}: Unsuported pixel output format")
                        .arg(_fileName));
            }
            _swsContext = sws_alloc_context();
            if (!_swsContext)
            {
                throw std::runtime_error(
                    string::Format("{0}: Cannot allocate context")
                        .arg(_fileName));
            }
            av_opt_set_defaults(_swsContext);
            r = av_opt_set_int(
                _swsContext, "srcw", width, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(
                _swsContext, "srch", height, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(
                _swsContext, "src_format", _avInputPixelFormat,
                                   AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(
                _swsContext, "dstw", width, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(
                _swsContext, "dsth", height, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(
                _swsContext, "dst_format", _avOutputPixelFormat,
                AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(
                _swsContext, "sws_flags", swsReadFlags,
                AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(
                _swsContext, "threads", 0, AV_OPT_SEARCH_CHILDREN);
            r = sws_init_context(_swsContext, nullptr, nullptr);
            if (r < 0)
            {
                throw std::runtime_error(
                    string::Format("{0}: Cannot initialize sws context")
                        .arg(_fileName));
            }

            // \@bug:
            //    We don't do a BT2020_NCL to BT709 conversion in
            //    software which is slow.
#ifdef OPENGL_BACKEND
            if (!image::isHDR(_hdr) && colorSpace != AVCOL_SPC_BT2020_NCL &&
                (colorSpace != AVCOL_SPC_UNSPECIFIED ||
                 width < 4096 || height < 2160))
            {
                int in_full = -1;
                int out_full = -1;
                int brightness = -1;
                int contrast = -1;
                int saturation = -1;
                int *inv_table = nullptr, *table = nullptr;

                sws_getColorspaceDetails(
                    _swsContext, &inv_table, &in_full, &table,
                    &out_full, &brightness, &contrast, &saturation);

                // \@note: sws_getCoefficients uses its own enum,
                //         which mostly matches AV_COL_SPC_* values,
                //         but we still do a special check here just in
                //         case.
                int in_color_space = SWS_CS_DEFAULT;
                switch (colorSpace)
                {
                case AVCOL_SPC_RGB:
                    in_color_space = SWS_CS_ITU601;
                    break;
                case AVCOL_SPC_BT709:
                    in_color_space = SWS_CS_ITU709;
                    break;
                case AVCOL_SPC_FCC:
                    in_color_space = SWS_CS_FCC;
                    break;
                    // case AVCOL_SPC_ITU624 (is not defined)
                    // can be NTSC or PAL in_color_space = SWS_CS_624;
                    // break;
                case AVCOL_SPC_SMPTE170M:
                    in_color_space = SWS_CS_SMPTE170M;
                    break;
                case AVCOL_SPC_SMPTE240M:
                    in_color_space = SWS_CS_SMPTE240M;
                    break;
                case AVCOL_SPC_BT2020_NCL:
                case AVCOL_SPC_BT2020_CL: // \@bug: this one is wrong
                    in_color_space = SWS_CS_BT2020;
                    break;
                default:
                    break;
                }

                in_full = (colorRange == AVCOL_RANGE_JPEG);
                out_full = (colorRange == AVCOL_RANGE_JPEG);

                int out_color_space = SWS_CS_ITU709;

                sws_setColorspaceDetails(
                    _swsContext, sws_getCoefficients(in_color_space),
                    in_full, sws_getCoefficients(out_color_space),
                    out_full, brightness, contrast, saturation);
            }

#endif
            _swsWidth = width;
            _swsHeight = height;
            _swsColorSpace = frame->colorspace;
            _swsColorRange = frame->color_range;
        }

        float ReadVideo::_getRotation(const AVStream* st)
        {
            float out = 0.F;

            const AVPacketSideData* psd = (const AVPacketSideData*)
                                          get_stream_side_data(st, AV_PKT_DATA_DISPLAYMATRIX);

            if (psd)
            {
                out = av_display_rotation_get(reinterpret_cast<const int32_t*>(psd));
            }
            return out;
        }

    } // namespace ffmpeg
} // namespace tl
