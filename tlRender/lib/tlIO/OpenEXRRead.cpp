// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// Copyright (c) 2024-Present Gonzalo Garramuño
// All rights reserved.

#include <tlIO/Normalize.h>
#include <tlIO/OpenEXRPrivate.h>

#include <tlCore/FileIO.h>
#include <tlCore/HDR.h>
#include <tlCore/Locale.h>
#include <tlCore/LogSystem.h>
#include <tlCore/StringFormat.h>

#include <ImfInputPart.h>
#include <ImfChannelList.h>
#include <ImfStandardAttributes.h>
#include <ImfRgbaFile.h>
#include <ImfTiledInputPart.h>

#include <ImathMatrix.h>
#include <ImathVec.h>
using namespace Imath;

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <sstream>
#include <vector>

namespace tl
{
    namespace exr
    {
        namespace
        {
            template <typename T>
            std::string serialize(const Imath::Box<Imath::Vec2<T> >& value)
            {
                std::stringstream ss;
                ss << value.min.x << " " << value.min.y << " " << value.max.x
                   << " " << value.max.y;
                return ss.str();
            }
        } // namespace

        struct IStream::Private
        {
            std::shared_ptr<file::FileIO> f;
            const uint8_t* p = nullptr;
            uint64_t size = 0;
            uint64_t pos = 0;
        };

        IStream::IStream(const std::string& fileName) :
            Imf::IStream(fileName.c_str()),
            _p(new Private)
        {
            TLRENDER_P();
            p.f = file::FileIO::create(fileName, file::Mode::Read);
            p.p = p.f->getMemoryP();
            p.size = p.f->getSize();
        }

        IStream::IStream(
            const std::string& fileName, const uint8_t* memoryP,
            size_t memorySize) :
            Imf::IStream(fileName.c_str()),
            _p(new Private)
        {
            TLRENDER_P();
            p.p = memoryP;
            p.size = memorySize;
        }

        IStream::~IStream() {}

        bool IStream::isMemoryMapped() const
        {
            return _p->p;
        }

        char* IStream::readMemoryMapped(int n)
        {
            TLRENDER_P();
            if (p.pos >= p.size || (p.pos + n) > p.size)
            {
                throw std::runtime_error(
                    string::Format("{0}: Error reading file").arg(fileName()));
            }
            char* out = nullptr;
            if (p.p)
            {
                out = const_cast<char*>(reinterpret_cast<const char*>(p.p)) +
                      p.pos;
                p.pos += n;
            }
            return out;
        }

        bool IStream::read(char c[], int n)
        {
            TLRENDER_P();
            if (p.pos >= p.size || (p.pos + n) > p.size)
            {
                throw std::runtime_error(
                    string::Format("{0}: Error reading file").arg(fileName()));
            }
            if (p.p)
            {
                std::memcpy(c, p.p + p.pos, n);
            }
            else
            {
                p.f->read(c, n);
            }
            p.pos += n;
            return p.pos < p.size;
        }

        uint64_t IStream::tellg()
        {
            return _p->pos;
        }

        void IStream::seekg(uint64_t pos)
        {
            TLRENDER_P();
            if (p.f)
            {
                p.f->seek(pos, file::SeekMode::Set);
            }
            p.pos = pos;
        }

        namespace
        {
            [[maybe_unused]] std::string getLabel(Imf::PixelType value)
            {
                const std::array<std::string, 3> data = {
                    "UInt", "Half", "Float"};
                return data[value];
            }

            struct DecodeSettings
            {
                ChannelGrouping channelGrouping = ChannelGrouping::Known;
                bool useRGBOnly = false;
                bool ignoreDisplayWindow = false;
                bool ignoreChromaticities = false;
                bool autoNormalize = false;
                int xLevel = -1;
                int yLevel = -1;
            };

            DecodeSettings getSettings(const io::Options& options)
            {
                DecodeSettings out;

                auto i = options.find("OpenEXR/ChannelGrouping");
                if (i != options.end())
                {
                    std::stringstream ss(i->second);
                    ss >> out.channelGrouping;
                }
                i = options.find("OpenEXR/IgnoreDisplayWindow");
                if (i != options.end())
                    out.ignoreDisplayWindow = std::atoi(i->second.c_str()) != 0;
                i = options.find("OpenEXR/UseRGBOnly");
                if (i != options.end())
                    out.useRGBOnly = std::atoi(i->second.c_str()) != 0;
                i = options.find("AutoNormalize");
                if (i != options.end())
                    out.autoNormalize = std::atoi(i->second.c_str()) != 0;
                i = options.find("IgnoreChromaticities");
                if (i != options.end())
                    out.ignoreChromaticities = std::atoi(i->second.c_str()) != 0;

                // A read always asks for a level; info alone does not.
                out.xLevel = -1;
                i = options.find("X Level");
                if (i != options.end())
                {
                    std::stringstream ss(i->second);
                    ss >> out.xLevel;
                }
                out.yLevel = -1;
                i = options.find("Y Level");
                if (i != options.end())
                {
                    std::stringstream ss(i->second);
                    ss >> out.yLevel;
                }
                return out;
            }

            class File
            {
            protected:
                // Compute the luminance coefficients dynamically from
                // the chromaticities
                Imath::V3f computeLuminanceCoefficients()
                {
                    // RGB -> XYZ matrix
                    const Imath::M44f& M = RGBtoXYZ(_chromaticities, 1);

                    // Extract the Y coefficients (second row of the matrix)
                    Imath::V3f Yw(M[1][0], M[1][1], M[1][2]);

                    // Normalize the Y coefficients so they sum to 1
                    float sum = Yw[0] + Yw[1] + Yw[2];
                    if (sum > 0.0f)
                    {
                        Yw /= sum;
                    }

                    return Yw;
                }

                // Floor division: OpenEXR addresses sub-sampled channels
                // with divp().
                static int floorDiv(int a, int b)
                {
                    return a >= 0 ? a / b : -((-a + b - 1) / b);
                }

                static bool isChroma(const std::string& name)
                {
                    return name == "RY" || name == "BY";
                }

                static bool hasChroma(const Layer& layer)
                {
                    for (const auto& c : layer.channels)
                    {
                        if (isChroma(c.name))
                            return true;
                    }
                    return false;
                }

                // Convert an interleaved Y, RY, BY (YC) image to RGB in
                // place.
                template <typename T>
                void ycToRgb(T* image, size_t numChannels, size_t pixels)
                {
                    const Imath::V3f yw = computeLuminanceCoefficients();
                    const float invGw = 1.F / yw[1];
                    for (size_t i = 0; i < pixels; ++i, image += numChannels)
                    {
                        const float Y = image[0];
                        const float R = (static_cast<float>(image[1]) + 1.F) * Y;
                        const float B = (static_cast<float>(image[2]) + 1.F) * Y;
                        const float G = (Y - R * yw[0] - B * yw[2]) * invGw;
                        image[0] = R;
                        image[1] = G;
                        image[2] = B;
                    }
                }

                //--------------------------------------------
                // Chromaticities
                // according to Rec. ITU-R BT.709-3
                //--------------------------------------------
                bool useChromaticities()
                {
                    return (
                        _chromaticities.red.x != 0.6400f ||
                        _chromaticities.red.y != 0.3300f ||
                        _chromaticities.green.x != 0.3000f ||
                        _chromaticities.green.y != 0.6000f ||
                        _chromaticities.blue.x != 0.1500f ||
                        _chromaticities.blue.y != 0.0600f ||
                        _chromaticities.white.x != 0.3127f ||
                        _chromaticities.white.y != 0.3290f);
                }

                void parseHeader(const Imf::Header& header, int part = 0)
                {
                    if (hasChromaticities(header))
                        _chromaticities = chromaticities(header);

                    // Get the display and data windows.
                    _displayWindow = fromImath(header.displayWindow());
                    _dataWindow = fromImath(header.dataWindow());
                    _intersectedWindow = math::intersect(_displayWindow,
                                                         _dataWindow);

                    std::string compressionName;
                    const Imf::Compression compression = header.compression();
                    Imf::getCompressionNameFromId(compression, compressionName);

                    int compressionNumScanlines =
                        Imf::getCompressionNumScanlines(compression);

                    bool isLossyCompression =
                        Imf::isLossyCompression(compression);

                    bool isValidDeepCompression =
                        Imf::isValidDeepCompression(compression);

                    if (auto logSystem = logSystemWeak.lock())
                    {
                        const std::string id =
                            string::Format("tl::io::exr::Read {0}").arg(this);
                        std::vector<std::string> s;
                        s.push_back(string::Format("\n"
                                                   "    file name: {0}\n"
                                                   "    display window {1}\n"
                                                   "    data window: {2}\n"
                                                   "    compression: {3}")
                                        .arg(_fileName)
                                        .arg(_displayWindow)
                                        .arg(_dataWindow)
                                        .arg(compressionName));
                        const auto& channels = header.channels();
                        for (auto i = channels.begin(); i != channels.end();
                             ++i)
                        {
                            std::stringstream ss2;
                            ss2 << "    channel " << i.name() << ": "
                                << getLabel(i.channel().type) << ", "
                                << i.channel().xSampling << "x"
                                << i.channel().ySampling;
                            s.push_back(ss2.str());
                        }
                        logSystem->print(id, string::join(s, '\n'));
                    }

                    // Get the tags.
                    readTags(header, _info.tags);

                    if (hasChromaticities(header))
                    {
                        using V2f = math::Vector2f;
                        const std::string& name =
                            image::primariesName(V2f(_chromaticities.red.x,
                                                     _chromaticities.red.y),
                                                 V2f(_chromaticities.green.x,
                                                     _chromaticities.green.y),
                                                 V2f(_chromaticities.blue.x,
                                                     _chromaticities.blue.y),
                                                 V2f(_chromaticities.white.x,
                                                     _chromaticities.white.y));
                        _info.tags["Video Color Primaries"] = name;
                    }

                    // Get the layers.
                    std::string view;
                    if (header.hasView())
                    {
                        view = header.view();
                        if (!view.empty() && view[0] != '.')
                        {
                            view.insert(view.begin(), '.');
                        }
                    }
                    // We will modify layers in place.
                    std::vector<Layer> layers =
                        getLayers(header.channels(), _channelGrouping);
                    // NOTE: The video info vector is indexed by layer, not
                    // by part number (a part can hold several layers, or
                    // none). Only the entries added for this part are
                    // filled in below.
                    size_t offset = _info.video.size();
                    _info.video.resize(offset + layers.size());
                    for (size_t i = 0; i < layers.size(); ++i)
                    {
                        layers[i].partNumber = part;
                        const auto& layer = layers[i];
                        _layers.push_back(layer);
                        auto& info = _info.video[offset + i];
                        info.compression = compressionName;
                        info.compressionNumScanlines =
                            compressionNumScanlines;
                        info.isLossyCompression = isLossyCompression;
                        info.isValidDeepCompression = isValidDeepCompression;
                        info.name = view + layer.name;
                        int w = std::max(_displayWindow.w(), _dataWindow.w());
                        int h = std::max(_displayWindow.h(), _dataWindow.h());
                        if (_ignoreDisplayWindow)
                        {
                            info.size.w = w;
                            info.size.h = h;
                        }
                        else
                        {
                            info.size.w = _displayWindow.w();
                            info.size.h = _displayWindow.h();
                        }
                        info.size.pixelAspectRatio = header.pixelAspectRatio();
                        switch (layer.channels[0].pixelType)
                        {
                        case Imf::PixelType::HALF:
                            info.pixelType =
                                image::getFloatType(layer.channels.size(), 16);
                            break;
                        case Imf::PixelType::FLOAT:
                            info.pixelType =
                                image::getFloatType(layer.channels.size(), 32);
                            break;
                        case Imf::PixelType::UINT:
                            info.pixelType =
                                image::getIntType(layer.channels.size(), 32);
                            break;
                        default:
                            break;
                        }
                        if (image::PixelType::kNone == info.pixelType)
                        {
                            throw std::runtime_error(
                                string::Format("{0}: Unsupported image type")
                                    .arg(_fileName));
                        }
                        info.layout.mirror.y = true;
                    }
                }

                void setLevelTags(const Imf::TiledInputPart& part)
                {
                    _info.tags["numXLevels"] = std::to_string(part.numXLevels());
                    _info.tags["numYLevels"] = std::to_string(part.numYLevels());
                }

                void readMipmap()
                {
                    int numXLevels = _t_part->numXLevels();
                    int numYLevels = _t_part->numYLevels();

                    if (_xLevel > numXLevels - 1)
                        _xLevel = numXLevels - 1;
                    if (_yLevel > numYLevels - 1)
                        _yLevel = numYLevels - 1;

                    Imf::Header header = _t_part->header();
                    header.dataWindow() =
                        _t_part->dataWindowForLevel(_xLevel, _yLevel);
                    header.displayWindow() = header.dataWindow();

                    parseHeader(header);
                }

            public:
                File(
                    const std::string& fileName, const file::MemoryRead* memory,
                    ChannelGrouping channelGrouping,
                    const bool ignoreDisplayWindow,
                    const bool ignoreChromaticities, const bool autoNormalize,
                    const bool useRGBOnly,
                    const int xLevel, const int yLevel,
                    const std::shared_ptr<log::System>& logSystem) :
                    _channelGrouping(channelGrouping),
                    _ignoreDisplayWindow(ignoreDisplayWindow),
                    _ignoreChromaticities(ignoreChromaticities),
                    _autoNormalize(autoNormalize),
                    _useRGBOnly(useRGBOnly),
                    _xLevel(xLevel),
                    _yLevel(yLevel)
                {
                    _fileName = fileName;

                    // Open the file.
                    if (memory)
                    {
                        _s.reset(new IStream(
                                     fileName.c_str(), memory->p, memory->size));
                    }
                    else
                    {
                        _s.reset(new IStream(fileName.c_str()));
                    }

                    _f.reset(new Imf::MultiPartInputFile(*_s));

                    const int partsCount = _f->parts();
                    if (partsCount == 0)
                    {
                        return;
                    }

                    if (_xLevel > 0 || _yLevel > 0)
                    {
                        // Mipmaps requested. The part MUST be tiled.
                        const Imf::Header& header = _f->header(0);
                        if (!header.hasTileDescription())
                        {
                            return;
                        }
                        else
                        {
                            // Safe to read mipmaps.
                            // Create a TiledInputPart for reading.
                            _t_part.reset(new Imf::TiledInputPart(*_f, 0));

                            setLevelTags(*_t_part);
                            readMipmap();
                        }
                    }
                    else
                    {
                        // Base level requested. Just parse headers.
                        for (int part = 0; part < partsCount; ++part)
                        {
                            const Imf::Header& header = _f->header(part);
                            parseHeader(header, part);

                            // Check for tiling and get counts for base level reads ---
                            // Only part 0 provides the level tags.
                            if (part == 0 && header.hasTileDescription())
                            {
                                Imf::TiledInputPart tempPart(*_f, part);
                                setLevelTags(tempPart);
                            }
                        }
                    }
                }

                const io::Info& getInfo() const
                    {
                        return _info;
                    }

                // Upscale the packed (half resolution, top-left aligned) RY or
                // BY channel of an interleaved image to full resolution.
                template <typename T>
                void upscaleRYBY(
                    T* image, size_t channel, size_t numChannels, int width,
                    int height)
                {
                    const int srcWidth = width / 2;
                    const int srcHeight = height / 2;
                    if (srcWidth < 1 || srcHeight < 1)
                        return;

                    // The horizontal taps are the same for every row.
                    std::vector<int> x0(width), x1(width);
                    std::vector<float> wx1(width);
                    for (int x = 0; x < width; ++x)
                    {
                        const float srcX = std::max(
                            (x + 0.5F) * srcWidth / static_cast<float>(width) -
                                0.5F,
                            0.F);
                        x0[x] = static_cast<int>(srcX);
                        x1[x] = std::min(x0[x] + 1, srcWidth - 1);
                        wx1[x] = srcX - x0[x];
                    }

                    // The result needs its own buffer: the source samples
                    // live in the top-left quarter that is overwritten.
                    std::vector<T> upscaled(static_cast<size_t>(width) * height);
                    for (int y = 0; y < height; ++y)
                    {
                        const float srcY = std::max(
                            (y + 0.5F) * srcHeight / static_cast<float>(height) -
                                0.5F,
                            0.F);
                        const int y0 = static_cast<int>(srcY);
                        const int y1 = std::min(y0 + 1, srcHeight - 1);
                        const float wy1 = srcY - y0;
                        const float wy0 = 1.F - wy1;
                        const T* row0 =
                            image + static_cast<size_t>(y0) * width * numChannels +
                            channel;
                        const T* row1 =
                            image + static_cast<size_t>(y1) * width * numChannels +
                            channel;
                        T* dst = upscaled.data() + static_cast<size_t>(y) * width;
                        for (int x = 0; x < width; ++x)
                        {
                            const float w1 = wx1[x];
                            const float w0 = 1.F - w1;
                            const size_t i0 = static_cast<size_t>(x0[x]) * numChannels;
                            const size_t i1 = static_cast<size_t>(x1[x]) * numChannels;
                            dst[x] = wy0 * (w0 * static_cast<float>(row0[i0]) +
                                            w1 * static_cast<float>(row0[i1])) +
                                     wy1 * (w0 * static_cast<float>(row1[i0]) +
                                            w1 * static_cast<float>(row1[i1]));
                        }
                    }

                    T* dst = image + channel;
                    for (size_t i = 0; i < upscaled.size(); ++i)
                        dst[i * numChannels] = upscaled[i];
                }

                template <typename T>
                void convertYCT(
                    T* image, size_t numChannels, const Layer& layer, int width,
                    int height)
                {
                    for (size_t c = 0; c < layer.channels.size(); ++c)
                    {
                        const Channel& channel = layer.channels[c];
                        if (isChroma(channel.name) && channel.sampling.x == 2 &&
                            channel.sampling.y == 2)
                        {
                            upscaleRYBY(image, c, numChannels, width, height);
                        }
                    }
                    ycToRgb(image, numChannels, static_cast<size_t>(width) * height);
                }

                // Convert a Y, RY, BY layer that was read into an image of the
                // given size to RGB.
                void convertYC(
                    uint8_t* data, const image::Info& info, const Layer& layer,
                    int width, int height)
                {
                    const size_t n = image::getChannelCount(info.pixelType);
                    switch (info.pixelType)
                    {
                    case image::PixelType::RGB_F16:
                    case image::PixelType::RGBA_F16:
                        convertYCT(
                            reinterpret_cast<half*>(data), n, layer, width, height);
                        break;
                    case image::PixelType::RGB_F32:
                    case image::PixelType::RGBA_F32:
                        convertYCT(
                            reinterpret_cast<float*>(data), n, layer, width, height);
                        break;
                    default:
                        break;
                    }
                }

                template <typename T>
                static void transformRGB(
                    T* p, size_t pixels, size_t numChannels, const Imath::M44f& M)
                {
                    for (size_t i = 0; i < pixels; ++i, p += numChannels)
                    {
                        const Imath::V3f out =
                            Imath::V3f(
                                static_cast<float>(p[0]), static_cast<float>(p[1]),
                                static_cast<float>(p[2])) *
                            M;
                        p[0] = out[0];
                        p[1] = out[1];
                        p[2] = out[2];
                    }
                }

                // Convert the whole image from the file's primaries to
                // Rec. 709. Pixels outside the file's data are zero, which
                // the transform leaves alone.
                void applyChromaticities(uint8_t* data, const image::Info& info)
                {
                    const Imf::Chromaticities rec709;
                    const Imath::M44f M =
                        RGBtoXYZ(_chromaticities, 1) * XYZtoRGB(rec709, 1);
                    const size_t pixels =
                        static_cast<size_t>(info.size.w) * info.size.h;
                    switch (info.pixelType)
                    {
                    case image::PixelType::RGB_F16:
                        transformRGB(reinterpret_cast<half*>(data), pixels, 3, M);
                        break;
                    case image::PixelType::RGBA_F16:
                        transformRGB(reinterpret_cast<half*>(data), pixels, 4, M);
                        break;
                    case image::PixelType::RGB_F32:
                        transformRGB(reinterpret_cast<float*>(data), pixels, 3, M);
                        break;
                    case image::PixelType::RGBA_F32:
                        transformRGB(reinterpret_cast<float*>(data), pixels, 4, M);
                        break;
                    default:
                        break;
                    }
                }

                // With the Vulkan backend RGB images are padded to RGBA so
                // they can be tightly packed. Returns true when a constant
                // alpha channel must be synthesized while reading.
                bool padToRGBA(
                    [[maybe_unused]] image::Info& info,
                    [[maybe_unused]] float& fakeA) const
                {
#ifdef VULKAN_BACKEND
                    if (!_useRGBOnly)
                    {
                        switch (info.pixelType)
                        {
                        case image::PixelType::RGB_F16:
                            info.pixelType = image::PixelType::RGBA_F16;
                            return true;
                        case image::PixelType::RGB_F32:
                            info.pixelType = image::PixelType::RGBA_F32;
                            return true;
                        case image::PixelType::RGB_U32:
                            info.pixelType = image::PixelType::RGBA_U32;
                            fakeA = std::numeric_limits<uint32_t>::max();
                            return true;
                        default:
                            break;
                        }
                    }
#endif
                    return false;
                }

                // Build the frame buffer for a layer. "data" is the first
                // pixel of the target image and "origin" the file coordinate
                // that pixel stands for. OpenEXR addresses pixel (x, y) from
                // (0, 0), so the base is shifted by the origin (divided by
                // the sampling for sub-sampled channels).
                static Imf::FrameBuffer makeFrameBuffer(
                    const Layer& layer, uint8_t* data,
                    const math::Vector2i& origin, size_t cb, size_t scb,
                    size_t channelByteCount, bool fakeAlpha, float fakeA)
                {
                    const ptrdiff_t xStride = static_cast<ptrdiff_t>(cb);
                    const ptrdiff_t yStride = static_cast<ptrdiff_t>(scb);
                    Imf::FrameBuffer out;
                    for (size_t c = 0; c < layer.channels.size(); ++c)
                    {
                        const Channel& channel = layer.channels[c];
                        char* base = reinterpret_cast<char*>(data) +
                                     static_cast<ptrdiff_t>(c * channelByteCount) -
                                     floorDiv(origin.x, channel.sampling.x) * xStride -
                                     floorDiv(origin.y, channel.sampling.y) * yStride;
                        out.insert(
                            channel.name.c_str(),
                            Imf::Slice(
                                channel.pixelType, base, cb, scb,
                                channel.sampling.x, channel.sampling.y, 0.F));
                    }
                    if (fakeAlpha)
                    {
                        char* base = reinterpret_cast<char*>(data) +
                                     static_cast<ptrdiff_t>(3 * channelByteCount) -
                                     origin.x * xStride - origin.y * yStride;
                        out.insert(
                            "fakeA",
                            Imf::Slice(
                                layer.channels[0].pixelType, base, cb, scb, 1, 1,
                                fakeA));
                    }
                    return out;
                }

                // Zero the part of the output that the file doesn't cover.
                static void zeroMargins(
                    uint8_t* data, size_t scb, int height,
                    const math::Vector2i& origin, const math::Box2i& region,
                    size_t cb)
                {
                    const size_t left = (region.min.x - origin.x) * cb;
                    const size_t right = left + region.w() * cb;
                    for (int y = 0; y < height; ++y)
                    {
                        uint8_t* row = data + y * scb;
                        const int fileY = origin.y + y;
                        if (fileY < region.min.y || fileY > region.max.y)
                        {
                            std::memset(row, 0, scb);
                        }
                        else
                        {
                            std::memset(row, 0, left);
                            std::memset(row + right, 0, scb - right);
                        }
                    }
                }

                // Decode into the frame buffer: all the tiles of the level,
                // or the scanlines minY to maxY.
                void readPixels(
                    const Layer& layer, Imf::TiledInputPart* tiled,
                    const Imf::FrameBuffer& frameBuffer, int minY, int maxY)
                {
                    if (tiled)
                    {
                        const int xLevel = std::max(_xLevel, 0);
                        const int yLevel = std::max(_yLevel, 0);
                        tiled->setFrameBuffer(frameBuffer);
                        // One call lets OpenEXR spread the tiles over its
                        // thread pool.
                        tiled->readTiles(
                            0, tiled->numXTiles(xLevel) - 1, 0,
                            tiled->numYTiles(yLevel) - 1, xLevel, yLevel);
                    }
                    else
                    {
                        Imf::InputPart in(*_f, layer.partNumber);
                        in.setFrameBuffer(frameBuffer);
                        in.readPixels(minY, maxY);
                    }
                }

                io::VideoData read(
                    const std::string& fileName,
                    const OTIO_NS::RationalTime& time,
                    const io::Options& options)
                {
                    io::VideoData out;

                    // Early exit.
                    if (!_f || _info.video.empty() || _layers.empty())
                        return out;

                    int layer = 0;
                    auto i = options.find("Layer");
                    if (i != options.end())
                    {
                        // Clamp to a valid range on both ends: an
                        // out-of-range or negative "Layer" option would
                        // otherwise index _layers[] out of bounds.
                        layer = std::max(
                            0,
                            std::min(
                                std::atoi(i->second.c_str()),
                                static_cast<int>(_info.video.size()) - 1));
                    }
                    const Layer& layerInfo = _layers[layer];
                    const Imf::Header& header = _f->header(layerInfo.partNumber);

                    // Update the window info unless this is a mipmap read
                    // (those were set in the constructor). The windows can
                    // change from frame to frame.
                    if (!_t_part)
                    {
                        const auto& displayWindow = header.displayWindow();
                        const auto& dataWindow = header.dataWindow();

                        _displayWindow = fromImath(displayWindow);
                        _dataWindow = fromImath(dataWindow);
                        _intersectedWindow = math::intersect(_displayWindow,
                                                             _dataWindow);

                        _info.tags["Display Window"] = serialize(displayWindow);
                        _info.tags["Data Window"] = serialize(dataWindow);
                    }

                    // The image that is returned.
                    const image::Info& imageInfo = _info.video[layer];
                    image::Info outInfo = imageInfo;
                    float fakeA = 1.F;
                    const bool fakeAlpha = padToRGBA(outInfo, fakeA);
                    out.image = image::Image::create(outInfo);
                    const int outW = outInfo.size.w;
                    const int outH = outInfo.size.h;
                    const size_t channelByteCount =
                        image::getBitDepth(imageInfo.pixelType) / 8;
                    const size_t cb =
                        image::getChannelCount(outInfo.pixelType) * channelByteCount;
                    const size_t scb = outW * cb;
                    uint8_t* outData = out.image->getData();

                    // File coordinate of the output's first pixel, and the
                    // part of the output that the file's pixels cover.
                    const math::Vector2i origin =
                        _ignoreDisplayWindow ? _dataWindow.min
                                             : _displayWindow.min;
                    const math::Box2i region =
                        _ignoreDisplayWindow ? _dataWindow : _intersectedWindow;
                    const bool empty = region.max.x < region.min.x ||
                                       region.max.y < region.min.y;

                    Imf::TiledInputPart* tiled = _t_part.get();
                    std::unique_ptr<Imf::TiledInputPart> tiledPart;
                    if (!tiled && header.hasTileDescription())
                    {
                        tiledPart.reset(
                            new Imf::TiledInputPart(*_f, layerInfo.partNumber));
                        tiled = tiledPart.get();
                    }
                    const bool yc = hasChroma(layerInfo);
                    bool subsampled = false;
                    for (const auto& c : layerInfo.channels)
                    {
                        if (c.sampling.x != 1 || c.sampling.y != 1)
                            subsampled = true;
                    }

                    // Decode straight into the output when the data window
                    // fits (tiles can't be clipped to the rows, scanlines
                    // can). Chroma up-scaling needs a tightly packed image.
                    const bool whole =
                        origin.x == _dataWindow.min.x &&
                        origin.y == _dataWindow.min.y &&
                        outW == _dataWindow.w() && outH == _dataWindow.h();
                    const bool columnsInside =
                        _dataWindow.min.x >= origin.x &&
                        _dataWindow.max.x - origin.x < outW;
                    const bool rowsInside =
                        _dataWindow.min.y >= origin.y &&
                        _dataWindow.max.y - origin.y < outH;
                    const bool direct =
                        columnsInside && (!tiled || rowsInside) && (!yc || whole);

                    if (empty)
                    {
                        std::memset(outData, 0, scb * outH);
                    }
                    else if (direct)
                    {
                        if (!whole)
                            zeroMargins(outData, scb, outH, origin, region, cb);
                        readPixels(
                            layerInfo, tiled,
                            makeFrameBuffer(
                                layerInfo, outData, origin, cb, scb,
                                channelByteCount, fakeAlpha, fakeA),
                            region.min.y, region.max.y);
                        if (yc)
                            convertYC(outData, outInfo, layerInfo, outW, outH);
                    }
                    else if (!tiled && !yc && !subsampled)
                    {
                        // Scanlines that must be cropped: decode a strip at
                        // a time into a small, cache-friendly buffer.
                        zeroMargins(outData, scb, outH, origin, region, cb);
                        constexpr int strip = 64;
                        const int stripRows = std::min(strip, region.h());
                        const size_t stripScb = _dataWindow.w() * cb;
                        std::vector<uint8_t> buf(stripScb * stripRows);
                        const size_t copySize = region.w() * cb;
                        for (int y0 = region.min.y; y0 <= region.max.y;
                             y0 += strip)
                        {
                            const int y1 = std::min(y0 + strip - 1, region.max.y);
                            readPixels(
                                layerInfo, nullptr,
                                makeFrameBuffer(
                                    layerInfo, buf.data(),
                                    math::Vector2i(_dataWindow.min.x, y0), cb,
                                    stripScb, channelByteCount, fakeAlpha,
                                    fakeA),
                                y0, y1);
                            for (int y = y0; y <= y1; ++y)
                            {
                                std::memcpy(
                                    outData + (y - origin.y) * scb +
                                        (region.min.x - origin.x) * cb,
                                    buf.data() + (y - y0) * stripScb +
                                        (region.min.x - _dataWindow.min.x) * cb,
                                    copySize);
                            }
                        }
                    }
                    else
                    {
                        // Tiles, or chroma that needs the whole image: decode
                        // the whole data window, then copy the part that is
                        // inside the output.
                        image::Info tmpInfo = outInfo;
                        tmpInfo.size.w = _dataWindow.w();
                        tmpInfo.size.h = _dataWindow.h();
                        auto tmp = image::Image::create(tmpInfo);
                        uint8_t* tmpData = tmp->getData();
                        const size_t tmpScb = tmpInfo.size.w * cb;
                        readPixels(
                            layerInfo, tiled,
                            makeFrameBuffer(
                                layerInfo, tmpData, _dataWindow.min, cb, tmpScb,
                                channelByteCount, fakeAlpha, fakeA),
                            _dataWindow.min.y, _dataWindow.max.y);
                        if (yc)
                            convertYC(
                                tmpData, tmpInfo, layerInfo, tmpInfo.size.w,
                                tmpInfo.size.h);

                        zeroMargins(outData, scb, outH, origin, region, cb);
                        const size_t copySize = region.w() * cb;
                        for (int y = region.min.y; y <= region.max.y; ++y)
                        {
                            std::memcpy(
                                outData + (y - origin.y) * scb +
                                    (region.min.x - origin.x) * cb,
                                tmpData + (y - _dataWindow.min.y) * tmpScb +
                                    (region.min.x - _dataWindow.min.x) * cb,
                                copySize);
                        }
                    }

                    // NOTE: Only the scanline path applies the chromaticities
                    // (tiled images never did).
                    if (!empty && !tiled && !_ignoreChromaticities &&
                        useChromaticities())
                    {
                        applyChromaticities(outData, outInfo);
                    }

                    if (_ignoreDisplayWindow &&
                        (_dataWindow.min.x < _displayWindow.min.x ||
                         _dataWindow.max.x > _displayWindow.max.x ||
                         _dataWindow.min.y < _displayWindow.min.y ||
                         _dataWindow.max.y > _displayWindow.max.y))
                    {
                        // Get the display and data windows which can
                        // change from frame to frame.
                        auto display = header.displayWindow();
                        auto data = header.dataWindow();

                        display.min.y += -data.min.y;
                        display.max.y += -data.min.y;
                        display.min.x += -data.min.x;
                        display.max.x += -data.min.x;
                        data.max.y += -data.min.y;
                        data.min.y = 0;
                        data.max.x += -data.min.x;
                        data.min.x = 0;

                        _info.tags["Display Window"] = serialize(display);
                        _info.tags["Data Window"] = serialize(data);
                    }

                    if (_autoNormalize && !empty)
                    {
                        // The part of the image that holds file pixels, in
                        // image coordinates.
                        math::Vector4f minimum, maximum;
                        io::normalizeImage(
                            minimum, maximum, out.image, imageInfo,
                            region.min.x - origin.x, region.max.x - origin.x,
                            region.min.y - origin.y, region.max.y - origin.y);

                        _info.tags["Autonormalize Minimum"] =
                            io::serialize(minimum);
                        _info.tags["Autonormalize Maximum"] =
                            io::serialize(maximum);
                    }

#if defined(__APPLE__) && !defined(VULKAN_BACKEND)
                    if (image::PixelType::RGB_F16 ==
                            out.image->getInfo().pixelType &&
                        1 == out.image->getInfo().layout.alignment)
                    {
                        image::Info planarInfo = out.image->getInfo();
                        planarInfo.pixelType = image::PixelType::RGB_F16_P;
                        auto planar = image::Image::create(planarInfo);

                        const size_t pixels =
                            static_cast<size_t>(planarInfo.size.w) *
                            planarInfo.size.h;
                        auto src = reinterpret_cast<const uint16_t*>(
                            out.image->getData());
                        auto r = reinterpret_cast<uint16_t*>(planar->getData());
                        uint16_t* g = r + pixels;
                        uint16_t* b = g + pixels;
                        for (size_t i = 0; i < pixels; ++i, src += 3)
                        {
                            r[i] = src[0];
                            g[i] = src[1];
                            b[i] = src[2];
                        }
                        out.image = planar;
                    }
#endif

                    io::addOtioTags(_info.tags, fileName, time);
                    out.image->setTags(_info.tags);
                    return out;
                }

            private:
                std::string _fileName;
                ChannelGrouping _channelGrouping = ChannelGrouping::Known;
                bool _autoNormalize = false;
                bool _ignoreDisplayWindow = false;
                bool _ignoreChromaticities = false;
                bool _useRGBOnly = false;
                int _xLevel;
                int _yLevel;
                std::weak_ptr<log::System> logSystemWeak;
                Imf::Chromaticities _chromaticities;
                std::unique_ptr<Imf::IStream> _s;
                std::unique_ptr<Imf::TiledInputPart> _t_part;
                std::unique_ptr<Imf::MultiPartInputFile> _f;
                math::Box2i _displayWindow;
                math::Box2i _dataWindow;
                math::Box2i _intersectedWindow;
                std::vector<Layer> _layers;
                io::Info _info;
            };
        } // namespace


        Decode::Decode()
        {}

        Decode::~Decode()
        {}

        std::shared_ptr<Decode> Decode::create()
        {
            return std::shared_ptr<Decode>(new Decode);
        }

        io::Info Decode::getInfo(
            const std::string& fileName,
            const file::MemoryRead* memory)
        {
            const DecodeSettings s;   // defaults, including levels of -1
            return File(
                fileName, memory, s.channelGrouping, s.ignoreDisplayWindow,
                s.ignoreChromaticities, s.autoNormalize, s.useRGBOnly,
                s.xLevel, s.yLevel, _logSystem.lock())
                .getInfo();
        }

        io::VideoData Decode::readVideo(
            const std::string& fileName,
            const file::MemoryRead* memory,
            const OTIO_NS::RationalTime& time,
            const io::Options& options)
        {
            const DecodeSettings s = getSettings(options);
            return File(
                fileName, memory, s.channelGrouping, s.ignoreDisplayWindow,
                s.ignoreChromaticities, s.autoNormalize, s.useRGBOnly,
                s.xLevel, s.yLevel, _logSystem.lock())
                .read(fileName, time, options);
        }


        double Decode::getSpeed(const io::Info& info, double defaultSpeed) const
        {
            double out = defaultSpeed;
            if (const auto i = info.tags.find("FramesPerSecond");
                i != info.tags.end())
            {
                locale::SetAndRestore saved;
                // The frames per second attribute is stored as a rational
                // value: "numerator denominator".
                std::stringstream ss(i->second);
                double n = 0.0;
                double d = 0.0;
                ss >> n >> d;
                if (d != 0.0)
                {
                    out = n / d;
                }
            }
            return out;
        }
    } // namespace exr
} // namespace tl
