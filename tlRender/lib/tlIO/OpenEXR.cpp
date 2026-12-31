// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#include <tlIO/OpenEXRPrivate.h>

#include <tlCore/Error.h>
#include <tlCore/String.h>
#include <tlCore/StringFormat.h>

#include <ImfChannelList.h>
#include <ImfDoubleAttribute.h>
#include <ImfFloatVectorAttribute.h>
#include <ImfFramesPerSecond.h>
#include <ImfIntAttribute.h>
#include <ImfStandardAttributes.h>
#include <ImfStdIO.h>
#include <ImfThreading.h>

#include <array>
#include <algorithm>
#include <map>
#include <set>
#include <thread>

namespace tl
{
    namespace exr
    {
        namespace
        {
            //! Set the number of threads OpenEXR uses within a single file,
            //! frames are also read in parallel (see SeqOptions::threadCount).
            void setThreadCount()
            {
                Imf::setGlobalThreadCount(std::thread::hardware_concurrency());
            }
        }


        TLRENDER_ENUM_IMPL(ChannelGrouping, "None", "Known", "All");
        TLRENDER_ENUM_SERIALIZE_IMPL(ChannelGrouping);

        Channel::Channel() {}

        Channel::Channel(
            const std::string& name, Imf::PixelType pixelType,
            const math::Vector2i& sampling) :
            name(name),
            pixelType(pixelType),
            sampling(sampling)
        {
        }

        Layer::Layer(
            const std::vector<Channel>& channels, bool luminanceChroma) :
            channels(channels),
            luminanceChroma(luminanceChroma)
        {
            std::vector<std::string> names;
            for (const auto& i : channels)
            {
                names.push_back(i.name);
            }
            name = getLayerName(names);
        }

        std::string getLayerName(const std::vector<std::string>& value)
        {
            // Keep the channel order, so that names read "R,G,B,A".
            std::vector<std::string> prefixes;
            std::vector<std::string> suffixes;
            for (const auto& i : value)
            {
                const size_t index = i.find_last_of('.');
                const std::string prefix = i.substr(0, index);
                if (std::find(prefixes.begin(), prefixes.end(), prefix) ==
                    prefixes.end())
                {
                    prefixes.push_back(prefix);
                }
                if (index != std::string::npos)
                {
                    suffixes.push_back(i.substr(index + 1));
                }
            }

            std::string out = string::join(prefixes, ',');
            if (!suffixes.empty())
            {
                out += '.';
                out += string::join(suffixes, ',');
            }
            return out;
        }

        Imf::ChannelList getDefaultLayer(const Imf::ChannelList& in)
        {
            Imf::ChannelList out;
            for (auto i = in.begin(); i != in.end(); ++i)
            {
                const std::string tmp(i.name());
                // Skip channels that belong to named sub-layers
                // (containing '.')
                if (tmp.find('.') != std::string::npos)
                {
                    continue;
                }
                out.insert(i.name(), i.channel());
            }
            return out;
        }

        const Imf::Channel*
        find(const Imf::ChannelList& in, std::string& channel)
        {
            const std::string channelLower = string::toLower(channel);
            for (auto i = in.begin(); i != in.end(); ++i)
            {
                const std::string inName(i.name());
                const size_t index = inName.find_last_of('.');
                const std::string tmp =
                    (index != std::string::npos)
                        ? inName.substr(index + 1, inName.size() - index - 1)
                        : inName;
                if (channelLower == string::toLower(tmp))
                {
                    channel = inName;
                    return &i.channel();
                }
            }
            return nullptr;
        }

        namespace
        {
            //! The accepted names for one component, in order of preference.
            using Aliases = std::vector<std::string>;

            //! Which channels of a known layer must match.
            enum class Match
            {
                Identical,       //!< Same pixel type, sampling, and linearity.
                LuminanceChroma  //!< Full size Y, half size RY and BY.
            };

            bool isMatch(
                const std::vector<const Imf::Channel*>& in, Match match)
            {
                for (size_t i = 0; i < in.size(); ++i)
                {
                    if (Match::Identical == match)
                    {
                        if (!(*in[0] == *in[i]))
                        {
                            return false;
                        }
                    }
                    else
                    {
                        const int sampling = 0 == i ? 1 : 2;
                        if (in[i]->xSampling != sampling ||
                            in[i]->ySampling != sampling)
                        {
                            return false;
                        }
                    }
                }
                return true;
            }

            //! Add a layer if every component is present, unused, and
            //! matching. The channels that are added are marked as used.
            bool addKnownLayer(
                const Imf::ChannelList& in,
                const std::vector<Aliases>& components,
                std::set<std::string>& used,
                std::vector<Layer>& out,
                Match match = Match::Identical)
            {
                std::vector<std::string> names;
                std::vector<const Imf::Channel*> found;
                for (const auto& aliases : components)
                {
                    for (const auto& alias : aliases)
                    {
                        std::string name = alias;
                        if (const Imf::Channel* channel = find(in, name))
                        {
                            if (0 == used.count(name))
                            {
                                names.push_back(name);
                                found.push_back(channel);
                            }
                            break;
                        }
                    }
                }
                if (found.size() != components.size() ||
                    !isMatch(found, match))
                {
                    return false;
                }

                std::vector<Channel> channels;
                for (size_t i = 0; i < found.size(); ++i)
                {
                    channels.push_back(fromImf(names[i], *found[i]));
                    used.insert(names[i]);
                }
                out.push_back(
                    Layer(channels, Match::LuminanceChroma == match));
                return true;
            }

            //! Add the layers for known channel configurations.
            void addKnownLayers(
                const Imf::ChannelList& in,
                std::set<std::string>& used,
                std::vector<Layer>& out)
            {
                const Aliases r = { "r", "red" };
                const Aliases g = { "g", "green" };
                const Aliases b = { "b", "blue" };
                const Aliases a = { "a", "alpha" };
                const Aliases x = { "x" };
                const Aliases y = { "y" };
                const Aliases z = { "z" };

                // RGBA, otherwise RGB.
                addKnownLayer(in, { r, g, b, a }, used, out) ||
                    addKnownLayer(in, { r, g, b }, used, out);

                // Luminance and XYZ, only the first match is added.
                // Luminance/chroma is tested before luminance/alpha so that
                // an alpha channel does not split Y from RY and BY.
                addKnownLayer(
                    in, { y, { "ry" }, { "by" } }, used, out,
                    Match::LuminanceChroma) ||
                    addKnownLayer(in, { y, a }, used, out) ||
                    addKnownLayer(in, { x, y, z }, used, out) ||
                    addKnownLayer(in, { x, y }, used, out) ||
                    addKnownLayer(in, { x }, used, out) ||
                    addKnownLayer(in, { y }, used, out) ||
                    addKnownLayer(in, { z }, used, out);

                // Colored mattes.
                addKnownLayer(
                    in, { { "ar" }, { "ag" }, { "ab" } }, used, out);
            }

            //! Get the layers for the channels of a single EXR layer.
            std::vector<Layer> _getLayers(
                const Imf::ChannelList& in, ChannelGrouping channelGrouping)
            {
                std::vector<Layer> out;
                std::set<std::string> used;
                if (channelGrouping != ChannelGrouping::kNone)
                {
                    addKnownLayers(in, used, out);
                }

                // Convert the remainder.
                for (auto i = in.begin(); i != in.end();)
                {
                    const std::string name = i.name();
                    const Imf::Channel& channel = i.channel();
                    ++i;
                    if (used.count(name))
                    {
                        continue;
                    }
                    std::vector<Channel> channels = { fromImf(name, channel) };
                    if (ChannelGrouping::All == channelGrouping)
                    {
                        // Group the following channels that match.
                        for (; i != in.end() && i.channel() == channel; ++i)
                        {
                            if (0 == used.count(i.name()))
                            {
                                channels.push_back(
                                    fromImf(i.name(), i.channel()));
                            }
                        }
                    }
                    out.push_back(Layer(channels));
                }
                return out;
            }

        } // namespace

        std::vector<Layer>
        getLayers(const Imf::ChannelList& in, ChannelGrouping channelGrouping)
        {
            // Split the channels by layer name, the text before the last '.'.
            // The default layer has an empty name and sorts first.
            std::map<std::string, Imf::ChannelList> layers;
            for (auto i = in.begin(); i != in.end(); ++i)
            {
                const std::string name = i.name();
                const size_t index = name.find_last_of('.');
                const std::string layerName = index != std::string::npos
                                                  ? name.substr(0, index)
                                                  : std::string();
                layers[layerName].insert(i.name(), i.channel());
            }

            std::vector<Layer> out;
            for (const auto& i : layers)
            {
                const auto tmp = _getLayers(i.second, channelGrouping);
                out.insert(out.end(), tmp.begin(), tmp.end());
            }
            return out;
        }

        namespace
        {
            template <typename T> std::string serialize(const T& value)
            {
                std::stringstream ss;
                ss << value;
                return ss.str();
            }

            template <typename T>
            void deserialize(const std::string& s, T& value)
            {
                std::stringstream ss(s);
                ss >> value;
            }

            template <typename T>
            std::string serialize(const Imath::Vec2<T>& value)
            {
                std::stringstream ss;
                ss << value.x << " " << value.y;
                return ss.str();
            }

            template <>
            void deserialize(const std::string& s, Imath::V2f& value)
            {
                std::stringstream ss(s);
                ss >> value.x;
                ss >> value.y;
            }

            template <typename T>
            std::string serialize(const Imath::Box<Imath::Vec2<T> >& value)
            {
                std::stringstream ss;
                ss << value.min.x << " " << value.min.y << " " << value.max.x
                   << " " << value.max.y;
                return ss.str();
            }

            template <>
            void deserialize(const std::string& s, Imath::Box2i& value)
            {
                std::stringstream ss(s);
                ss >> value.min.x;
                ss >> value.min.y;
                ss >> value.max.x;
                ss >> value.max.y;
            }

            template <typename T>
            std::string serialize(const Imath::Matrix44<T>& value)
            {
                std::vector<std::string> s;
                for (size_t j = 0; j < 4; ++j)
                {
                    for (size_t i = 0; i < 4; ++i)
                    {
                        s.push_back(string::Format("{0}").arg(value.x[j][i]));
                    }
                }
                return string::join(s, ' ');
            }

            template <>
            void deserialize(const std::string& s, Imath::M44f& value)
            {
                std::stringstream ss(s);
                for (size_t j = 0; j < 4; ++j)
                {
                    for (size_t i = 0; i < 4; ++i)
                    {
                        ss >> value.x[j][i];
                    }
                }
            }

            template <> std::string serialize(const Imf::TileDescription& value)
            {
                std::stringstream ss;
                ss << value.xSize << " " << value.ySize << " " << value.mode
                   << " " << value.roundingMode;
                return ss.str();
            }

            template <> std::string serialize(const Imf::LineOrder& value)
            {
                switch (value)
                {
                case Imf::LineOrder::INCREASING_Y:
                    return "Increasing Y";
                case Imf::LineOrder::DECREASING_Y:
                    return "Decreasing Y";
                case Imf::LineOrder::RANDOM_Y:
                    return "Random Y";
                default:
                    return "Unknown";
                }
            }

            template <> std::string serialize(const Imf::Chromaticities& value)
            {
                std::stringstream ss;
                ss << value.red.x << " " << value.red.y << " " << value.green.x
                   << " " << value.green.y << " " << value.blue.x << " "
                   << value.blue.y << " " << value.white.x << " "
                   << value.white.y;
                return ss.str();
            }

            template <>
            void deserialize(const std::string& s, std::string& value)
            {
                value = s;
            }

            template <>
            void deserialize(const std::string& s, Imf::Chromaticities& value)
            {
                std::stringstream ss(s);
                ss >> value.red.x;
                ss >> value.red.y;
                ss >> value.green.x;
                ss >> value.green.y;
                ss >> value.blue.x;
                ss >> value.blue.y;
                ss >> value.white.x;
                ss >> value.white.y;
            }

            template <> std::string serialize(const Imf::Rational& value)
            {
                std::stringstream ss;
                ss << value.n << " " << value.d;
                return ss.str();
            }

            template <>
            void deserialize(const std::string& s, Imf::Rational& value)
            {
                std::stringstream ss(s);
                ss >> value.n;
                ss >> value.d;
            }

            template <> std::string serialize(const Imf::KeyCode& value)
            {
                return string::Format("{0}:{1}:{2}:{3}:{4}:{5}:{6}")
                    .arg(value.filmMfcCode())
                    .arg(value.filmType())
                    .arg(value.prefix())
                    .arg(value.count())
                    .arg(value.perfOffset())
                    .arg(value.perfsPerFrame())
                    .arg(value.perfsPerCount());
            }

            template <>
            void deserialize(const std::string& s, Imf::KeyCode& value)
            {
                auto split = string::split(s, ':');
                if (split.size() != 7)
                {
                    throw error::ParseError();
                }
                value.setFilmMfcCode(std::atoi(split[0].c_str()));
                value.setFilmType(std::atoi(split[1].c_str()));
                value.setPrefix(std::atoi(split[2].c_str()));
                value.setCount(std::atoi(split[3].c_str()));
                value.setPerfOffset(std::atoi(split[4].c_str()));
                value.setPerfsPerFrame(std::atoi(split[5].c_str()));
                value.setPerfsPerCount(std::atoi(split[6].c_str()));
            }

            template <> std::string serialize(const Imf::TimeCode& value)
            {
                return string::Format("{0}:{1}:{2}:{3}")
                    .arg(value.hours(), 2, '0')
                    .arg(value.minutes(), 2, '0')
                    .arg(value.seconds(), 2, '0')
                    .arg(value.frame(), 2, '0');
            }

            template <>
            void deserialize(const std::string& s, Imf::TimeCode& value)
            {
                auto split = string::split(s, ':');
                if (split.size() != 4)
                {
                    throw error::ParseError();
                }
                value.setHours(std::atoi(split[0].c_str()));
                value.setMinutes(std::atoi(split[1].c_str()));
                value.setSeconds(std::atoi(split[2].c_str()));
                value.setFrame(std::atoi(split[3].c_str()));
            }

            template <> std::string serialize(const Imf::Envmap& value)
            {
                std::stringstream ss;
                ss << value;
                return ss.str();
            }

            template <>
            void deserialize(const std::string& s, Imf::Envmap& value)
            {
                std::stringstream ss(s);
                int tmp = 0;
                ss >> tmp;
                value = static_cast<Imf::Envmap>(tmp);
            }

            template <> std::string serialize(const Imf::StringVector& value)
            {
                std::stringstream ss;
                for (const auto& i : value)
                {
                    ss << std::string(
                        string::Format("{0}:{1}").arg(i.size()).arg(i));
                }
                return ss.str();
            }

            template <>
            void deserialize(const std::string& s, Imf::StringVector& value)
            {
                std::string tmp = s;
                while (!tmp.empty())
                {
                    auto split = string::split(tmp, ':');
                    if (split.size() < 2)
                    {
                        throw error::ParseError();
                    }
                    int size = std::atoi(split[0].c_str());
                    split.erase(split.begin());
                    tmp = string::join(split, ':');
                    value.push_back(tmp.substr(0, size));
                    tmp.erase(0, size);
                }
            }

            template <> std::string serialize(const Imf::DeepImageState& value)
            {
                std::stringstream ss;
                ss << value;
                return ss.str();
            }

            template <>
            void deserialize(const std::string& s, Imf::DeepImageState& value)
            {
                std::stringstream ss(s);
                int tmp = 0;
                ss >> tmp;
                value = static_cast<Imf::DeepImageState>(tmp);
            }

#define TLRENDER_SERIALIZE_STD_ATTR(NAME, NAME_LOWER)                          \
    if (has##NAME(header))                                                     \
    {                                                                          \
        tags[#NAME] = serialize(NAME_LOWER##Attribute(header).value());        \
    }

#define TLRENDER_DESERIALIZE_STD_ATTR(NAME, TYPE)                              \
    {                                                                          \
        auto i = tags.find(#NAME);                                             \
        if (i != tags.end())                                                   \
        {                                                                      \
            TYPE v;                                                            \
            deserialize(i->second, v);                                         \
            add##NAME(header, v);                                              \
        }                                                                      \
    }

        } // namespace

// Some OpenEXR standard attributes are deprecated but still commonly present
// in real-world files (e.g. the ACES rendering/look transforms). We still
// want to read and write them, so locally silence the deprecation warnings
// rather than break a -Werror build.
#if defined(_MSC_VER)
#  define TLRENDER_PUSH_IGNORE_DEPRECATED \
    __pragma(warning(push)) __pragma(warning(disable : 4996))
#  define TLRENDER_POP_IGNORE_DEPRECATED __pragma(warning(pop))
#elif defined(__clang__)
#  define TLRENDER_PUSH_IGNORE_DEPRECATED \
    _Pragma("clang diagnostic push") \
    _Pragma("clang diagnostic ignored \"-Wdeprecated-declarations\"")
#  define TLRENDER_POP_IGNORE_DEPRECATED _Pragma("clang diagnostic pop")
#elif defined(__GNUC__)
#  define TLRENDER_PUSH_IGNORE_DEPRECATED \
    _Pragma("GCC diagnostic push") \
    _Pragma("GCC diagnostic ignored \"-Wdeprecated-declarations\"")
#  define TLRENDER_POP_IGNORE_DEPRECATED _Pragma("GCC diagnostic pop")
#else
#  define TLRENDER_PUSH_IGNORE_DEPRECATED
#  define TLRENDER_POP_IGNORE_DEPRECATED
#endif

        void readTags(const Imf::Header& header, image::Tags& tags)
        {
            // Predefined attributes.
            tags["Display Window"] = serialize(header.displayWindow());
            tags["Data Window"] = serialize(header.dataWindow());
            tags["Screen Window Center"] =
                serialize(header.screenWindowCenter());
            tags["Screen Window Width"] = serialize(header.screenWindowWidth());
            {
                std::vector<std::string> values;
                for (auto i = header.channels().begin();
                     i != header.channels().end(); ++i)
                {
                    values.push_back(i.name());
                }
                tags["Channels"] = string::join(values, " ");
            }
            tags["Line Order"] = serialize(header.lineOrder());

            // Multipart attributes.
            if (header.hasName())
            {
                tags["Name"] = header.name();
            }
            if (header.hasType())
            {
                tags["Type"] = header.type();
            }
            if (header.hasVersion())
            {
                tags["Version"] = serialize(header.version());
            }
            if (header.hasChunkCount())
            {
                tags["Chunk Count"] = serialize(header.chunkCount());
            }
            if (header.hasView())
            {
                tags["View"] = header.view();
            }

            // Tile description.
            if (header.hasTileDescription())
            {
                tags["Tile"] = serialize(header.tileDescription());
            }

            // Standard attributes.
            TLRENDER_SERIALIZE_STD_ATTR(AdoptedNeutral, adoptedNeutral);
            TLRENDER_SERIALIZE_STD_ATTR(Altitude, altitude);
            TLRENDER_SERIALIZE_STD_ATTR(Aperture, aperture);
            TLRENDER_SERIALIZE_STD_ATTR(
                AscFramingDecisionList, ascFramingDecisionList);
            TLRENDER_SERIALIZE_STD_ATTR(CameraCCTSetting, cameraCCTSetting);
            TLRENDER_SERIALIZE_STD_ATTR(CameraColorBalance, cameraColorBalance);
            TLRENDER_SERIALIZE_STD_ATTR(
                CameraFirmwareVersion, cameraFirmwareVersion);
            TLRENDER_SERIALIZE_STD_ATTR(CameraLabel, cameraLabel);
            TLRENDER_SERIALIZE_STD_ATTR(CameraMake, cameraMake);
            TLRENDER_SERIALIZE_STD_ATTR(CameraModel, cameraModel);
            TLRENDER_SERIALIZE_STD_ATTR(CameraSerialNumber, cameraSerialNumber);
            TLRENDER_SERIALIZE_STD_ATTR(CameraTintSetting, cameraTintSetting);
            TLRENDER_SERIALIZE_STD_ATTR(CameraUuid, cameraUuid);
            TLRENDER_SERIALIZE_STD_ATTR(CapDate, capDate);
            TLRENDER_SERIALIZE_STD_ATTR(CaptureRate, captureRate);
            TLRENDER_SERIALIZE_STD_ATTR(Chromaticities, chromaticities);
            TLRENDER_SERIALIZE_STD_ATTR(ColorInteropID, colorInteropID);
            TLRENDER_SERIALIZE_STD_ATTR(Comments, comments);
            TLRENDER_SERIALIZE_STD_ATTR(DeepImageState, deepImageState);
            TLRENDER_SERIALIZE_STD_ATTR(
                EffectiveFocalLength, effectiveFocalLength);
            TLRENDER_SERIALIZE_STD_ATTR(Envmap, envmap);
            TLRENDER_SERIALIZE_STD_ATTR(
                EntrancePupilOffset, entrancePupilOffset);
            TLRENDER_SERIALIZE_STD_ATTR(ExpTime, expTime);
            TLRENDER_SERIALIZE_STD_ATTR(Focus, focus);
            TLRENDER_SERIALIZE_STD_ATTR(FramesPerSecond, framesPerSecond);
            TLRENDER_SERIALIZE_STD_ATTR(ImageCounter, imageCounter);
            TLRENDER_SERIALIZE_STD_ATTR(IsoSpeed, isoSpeed);
            TLRENDER_SERIALIZE_STD_ATTR(KeyCode, keyCode);
            TLRENDER_SERIALIZE_STD_ATTR(Latitude, latitude);
            TLRENDER_SERIALIZE_STD_ATTR(
                LensFirmwareVersion, lensFirmwareVersion);
            TLRENDER_SERIALIZE_STD_ATTR(LensMake, lensMake);
            TLRENDER_SERIALIZE_STD_ATTR(LensModel, lensModel);
            TLRENDER_SERIALIZE_STD_ATTR(LensSerialNumber, lensSerialNumber);
            TLRENDER_SERIALIZE_STD_ATTR(Longitude, longitude);
            TLRENDER_PUSH_IGNORE_DEPRECATED
            TLRENDER_SERIALIZE_STD_ATTR(LookModTransform, lookModTransform);
            TLRENDER_POP_IGNORE_DEPRECATED
            TLRENDER_SERIALIZE_STD_ATTR(MultiView, multiView);
            TLRENDER_SERIALIZE_STD_ATTR(NominalFocalLength, nominalFocalLength);
            TLRENDER_SERIALIZE_STD_ATTR(OriginalDataWindow, originalDataWindow);
            TLRENDER_SERIALIZE_STD_ATTR(Owner, owner);
            TLRENDER_SERIALIZE_STD_ATTR(PinholeFocalLength, pinholeFocalLength);
            TLRENDER_SERIALIZE_STD_ATTR(ReelName, reelName);
            TLRENDER_PUSH_IGNORE_DEPRECATED
            TLRENDER_SERIALIZE_STD_ATTR(RenderingTransform, renderingTransform);
            TLRENDER_POP_IGNORE_DEPRECATED
            TLRENDER_SERIALIZE_STD_ATTR(
                SensorAcquisitionRectangle, sensorAcquisitionRectangle);
            TLRENDER_SERIALIZE_STD_ATTR(
                SensorOverallDimensions, sensorOverallDimensions);
            TLRENDER_SERIALIZE_STD_ATTR(
                SensorPhotositePitch, sensorPhotositePitch);
            TLRENDER_SERIALIZE_STD_ATTR(ShutterAngle, shutterAngle);
            TLRENDER_SERIALIZE_STD_ATTR(TStop, tStop);
            TLRENDER_SERIALIZE_STD_ATTR(TimeCode, timeCode);
            TLRENDER_SERIALIZE_STD_ATTR(UtcOffset, utcOffset);
            TLRENDER_SERIALIZE_STD_ATTR(WhiteLuminance, whiteLuminance);
            TLRENDER_SERIALIZE_STD_ATTR(WorldToCamera, worldToCamera);
            TLRENDER_SERIALIZE_STD_ATTR(WorldToNDC, worldToNDC);
            TLRENDER_SERIALIZE_STD_ATTR(Wrapmodes, wrapmodes);
            TLRENDER_SERIALIZE_STD_ATTR(XDensity, xDensity);
        }

        void
        writeTags(const image::Tags& tags, double speed, Imf::Header& header)
        {
            // Standard attributes.
            TLRENDER_DESERIALIZE_STD_ATTR(AdoptedNeutral, Imath::V2f);
            TLRENDER_DESERIALIZE_STD_ATTR(Altitude, float);
            TLRENDER_DESERIALIZE_STD_ATTR(Aperture, float);
            TLRENDER_DESERIALIZE_STD_ATTR(AscFramingDecisionList, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraCCTSetting, float);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraColorBalance, Imath::V2f);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraFirmwareVersion, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraLabel, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraMake, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraModel, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraSerialNumber, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraTintSetting, float);
            TLRENDER_DESERIALIZE_STD_ATTR(CameraUuid, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CapDate, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CaptureRate, Imf::Rational);
            TLRENDER_DESERIALIZE_STD_ATTR(Chromaticities, Imf::Chromaticities);
            TLRENDER_DESERIALIZE_STD_ATTR(ColorInteropID, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(Comments, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(DeepImageState, Imf::DeepImageState);
            TLRENDER_DESERIALIZE_STD_ATTR(EffectiveFocalLength, float);
            TLRENDER_DESERIALIZE_STD_ATTR(EntrancePupilOffset, float);
            TLRENDER_DESERIALIZE_STD_ATTR(Envmap, Imf::Envmap);
            TLRENDER_DESERIALIZE_STD_ATTR(ExpTime, float);
            TLRENDER_DESERIALIZE_STD_ATTR(Focus, float);
            TLRENDER_DESERIALIZE_STD_ATTR(FramesPerSecond, Imf::Rational);
            TLRENDER_DESERIALIZE_STD_ATTR(ImageCounter, int);
            TLRENDER_DESERIALIZE_STD_ATTR(IsoSpeed, float);
            TLRENDER_DESERIALIZE_STD_ATTR(KeyCode, Imf::KeyCode);
            TLRENDER_DESERIALIZE_STD_ATTR(Latitude, float);
            TLRENDER_DESERIALIZE_STD_ATTR(LensFirmwareVersion, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(LensMake, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(LensModel, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(LensSerialNumber, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(Longitude, float);
            TLRENDER_DESERIALIZE_STD_ATTR(MultiView, Imf::StringVector);
            TLRENDER_DESERIALIZE_STD_ATTR(NominalFocalLength, float);
            TLRENDER_DESERIALIZE_STD_ATTR(OriginalDataWindow, Imath::Box2i);
            TLRENDER_DESERIALIZE_STD_ATTR(Owner, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(PinholeFocalLength, float);
            TLRENDER_DESERIALIZE_STD_ATTR(ReelName, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(
                SensorAcquisitionRectangle, Imath::Box2i);
            TLRENDER_DESERIALIZE_STD_ATTR(SensorCenterOffset, Imath::V2f);
            TLRENDER_DESERIALIZE_STD_ATTR(SensorPhotositePitch, float);
            TLRENDER_DESERIALIZE_STD_ATTR(ShutterAngle, float);
            TLRENDER_DESERIALIZE_STD_ATTR(TStop, float);
            TLRENDER_DESERIALIZE_STD_ATTR(TimeCode, Imf::TimeCode);
            TLRENDER_DESERIALIZE_STD_ATTR(UtcOffset, float);
            TLRENDER_DESERIALIZE_STD_ATTR(WhiteLuminance, float);
            TLRENDER_DESERIALIZE_STD_ATTR(WorldToCamera, Imath::M44f);
            TLRENDER_DESERIALIZE_STD_ATTR(WorldToNDC, Imath::M44f);
            TLRENDER_DESERIALIZE_STD_ATTR(Wrapmodes, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(XDensity, float);
            {
                const auto speedRational = time::toRational(speed);
                addFramesPerSecond(
                    header,
                    Imf::Rational(speedRational.first, speedRational.second));
            }
        }

        math::Box2i fromImath(const Imath::Box2i& value)
        {
            return math::Box2i(
                math::Vector2i(value.min.x, value.min.y),
                math::Vector2i(value.max.x, value.max.y));
        }

        Channel fromImf(const std::string& name, const Imf::Channel& channel)
        {
            return Channel(
                name, channel.type,
                math::Vector2i(channel.xSampling, channel.ySampling));
        }

        //! Convert to an Imf pixel type.
        Imf::PixelType toImf(const image::PixelType& pixelType)
        {
            switch (pixelType)
            {
            case image::PixelType::L_F32:
            case image::PixelType::LA_F32:
            case image::PixelType::RGB_F32:
            case image::PixelType::RGBA_F32:
                return Imf::FLOAT;
            case image::PixelType::L_U32:
            case image::PixelType::LA_U32:
            case image::PixelType::RGB_U32:
            case image::PixelType::RGBA_U32:
                return Imf::UINT;
            case image::PixelType::L_F16:
            case image::PixelType::LA_F16:
            case image::PixelType::RGB_F16:
            case image::PixelType::RGBA_F16:
            default:
                return Imf::HALF;
            }
        }

        void ReadPlugin::_init(
            const std::shared_ptr<log::System>& logSystem)
        {
            std::map<std::string, io::FileType> extensions;
            extensions[".exr"] = io::FileType::Sequence;
            extensions[".sxr"] = io::FileType::Sequence;
            io::IReadPlugin::_init("OpenEXR", extensions, logSystem);

            setThreadCount();
        }

        ReadPlugin::ReadPlugin() {}

        std::shared_ptr<ReadPlugin> ReadPlugin::create(
            const std::shared_ptr<log::System>& logSystem)
        {
            auto out = std::shared_ptr<ReadPlugin>(new ReadPlugin);
            out->_init(logSystem);
            return out;
        }

        std::shared_ptr<io::IDecode> ReadPlugin::decode(const io::Options&)
        {
            return Decode::create();
        }

        std::string ReadPlugin::getPluginInfo(const io::Options&) const
        {
            return string::Format("{0}.{1}.{2}").
                arg(OPENEXR_VERSION_MAJOR).
                arg(OPENEXR_VERSION_MINOR).
                arg(OPENEXR_VERSION_PATCH);
        }

        WritePlugin::WritePlugin()
        {}

        void WritePlugin::_init(const std::shared_ptr<log::System>& logSystem)
        {
            // Get formats.
            std::map<std::string, io::FileType> extensions;
            extensions[".exr"] = io::FileType::Sequence;
            extensions[".sxr"] = io::FileType::Sequence;

            IWritePlugin::_init("OpenEXR", extensions, logSystem);

            setThreadCount();
       }

        std::shared_ptr<WritePlugin> WritePlugin::create(
            const std::shared_ptr<log::System>& logSystem)
        {
            auto out = std::shared_ptr<WritePlugin>(new WritePlugin);
            out->_init(logSystem);
            return out;
        }

        image::Info WritePlugin::getInfo(
            const image::Info& info, const io::Options& options) const
        {
            image::Info out;
            out.size = info.size;
            switch (info.pixelType)
            {
            case image::PixelType::L_U8:
                out.pixelType = image::PixelType::L_F16;
                break;
            case image::PixelType::LA_U8:
                out.pixelType = image::PixelType::LA_F16;
                break;
            case image::PixelType::YUV_420P_U12:
            case image::PixelType::YUV_422P_U12:
            case image::PixelType::YUV_444P_U12:
            case image::PixelType::YUV_420P_U16:
            case image::PixelType::YUV_422P_U16:
            case image::PixelType::YUV_444P_U16:
            case image::PixelType::RGB_U8:
                out.pixelType = image::PixelType::RGB_F16;
                break;
            case image::PixelType::RGBA_U8:
                out.pixelType = image::PixelType::RGBA_F16;
                break;
            case image::PixelType::L_F16:
            case image::PixelType::LA_F16:
            case image::PixelType::RGB_F16:
            case image::PixelType::RGBA_F16:
            case image::PixelType::RGB_F32:
            case image::PixelType::RGBA_F32:
            case image::PixelType::L_U32:
            case image::PixelType::LA_U32:
            case image::PixelType::RGB_U32:
            case image::PixelType::RGBA_U32:
                out.pixelType = info.pixelType;
            default:
                break;
            }
            return out;
        }

        std::shared_ptr<io::IWrite> WritePlugin::write(
            const file::Path& path, const io::Info& info,
            const io::Options& options)
        {
            if (info.video.empty() ||
                (!info.video.empty() &&
                 !_isCompatible(info.video[0], options)))
                throw std::runtime_error(string::Format("{0}: {1}")
                                             .arg(path.get())
                                             .arg("Unsupported video depth"));
            return Write::create(path, info, options, _logSystem.lock());
        }

        std::string WritePlugin::getPluginInfo(const io::Options&) const
        {
            return string::Format("{0}.{1}.{2}").
                arg(OPENEXR_VERSION_MAJOR).
                arg(OPENEXR_VERSION_MINOR).
                arg(OPENEXR_VERSION_PATCH);
        }
    } // namespace exr
} // namespace tl
