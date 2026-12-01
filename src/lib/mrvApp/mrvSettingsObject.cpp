// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.


 #include "mrvApp/mrvSettingsObject.h"

 #include "mrvFl/mrvIO.h"

 #include "mrvCore/mrvFile.h"

 #include "mrvOS/mrvMemory.h"
 #include "mrvOS/mrvOS.h"


 #if defined(TLRENDER_USD)
 #    include "mrvOptions/mrvUSD.h"
 #endif // TLRENDER_USD

 #include <tlCore/Memory.h>
 #include <tlCore/StringFormat.h>

 #include <tlTimeline/Player.h>
 #include <tlTimeline/Timeline.h>

 #include <tlTimelineUI/IItem.h>

 #include <FL/Fl.H>

 #include <cstdlib>
 #include <string>
 #include <vector>
 #include <map>
 #include <unordered_set>
 #include <algorithm>
 #include <filesystem>
 namespace fs = std::filesystem;

 namespace mrv
 {
     namespace
     {
         const char* kModule = "settings";
         const int kRecentFilesMax = 10;
         const int kRecentHostsMax = 10;
         const int kRecentPythonScriptsMax = 10;
     } // namespace

     namespace
     {
     }

     struct SettingsObject::Private
     {
         std::map<std::string, std_any> defaultValues;
         std::map<std::string, std_any> settings;
         std::vector<std::string> recentFiles;
         std::vector<std::string> recentHosts;
         std::vector<std::string> pythonScripts;
     };

     SettingsObject::SettingsObject() :
         _p(new Private)
     {
         TLRENDER_P();

         // GUI Window defaults (all panels)
         p.defaultValues["gui/Annotations/Window"] = 0;
         p.defaultValues["gui/Background/Window"] = 0;
         p.defaultValues["gui/Color Area/Window"] = 0;
         p.defaultValues["gui/Color/Window"] = 0;
         p.defaultValues["gui/Compare/Window"] = 0;
         p.defaultValues["gui/Devices/Window"] = 0;
         p.defaultValues["gui/Environment Map/Window"] = 0;
         p.defaultValues["gui/Files/Window"] = 0;
         p.defaultValues["gui/Histogram/Window"] = 0;
         p.defaultValues["gui/Media Info/Window"] = 0;
         p.defaultValues["gui/NDI/Window"] = 0;
         p.defaultValues["gui/Network/Window"] = 0;
         p.defaultValues["gui/Playlist/Window"] = 0;
         p.defaultValues["gui/Settings/Window"] = 0;
         p.defaultValues["gui/Stereo 3D/Window"] = 0;
         p.defaultValues["gui/USD/Window"] = 0;

         p.defaultValues["gui/Files/WindowW"] = 400;
         p.defaultValues["gui/Compare/WindowW"] = 400;
         p.defaultValues["gui/Stereo 3D/WindowW"] = 400;

         p.defaultValues["gui/Logs/Window"] = 1;
         p.defaultValues["gui/Logs/WindowW"] = 800;
         p.defaultValues["gui/Logs/WindowH"] = 400;

         p.defaultValues["gui/Python/Window"] = 1;
         p.defaultValues["gui/Python/WindowW"] = 640;
         p.defaultValues["gui/Python/WindowH"] = 400;

         p.defaultValues["NDI/Output/Stream Name"] = "mrv2";
         p.defaultValues["NDI/HDRData"] = "";
         p.defaultValues["BMD/HDRData"] = "";

         uint64_t totalVirtualMem = 0;
         uint64_t virtualMemUsed = 0;
         uint64_t virtualMemUsedByMe = 0;
         uint64_t totalPhysMem = 0;
         uint64_t physMemUsed = 0;
         uint64_t physMemUsedByMe = 0;
         memory_information(
             totalVirtualMem, virtualMemUsed, virtualMemUsedByMe, totalPhysMem,
             physMemUsed, physMemUsedByMe);
         totalPhysMem /= 1024;

         p.defaultValues["Timeline/Editable"] = true;
         p.defaultValues["Timeline/TrackInfo"] =
             timelineui::DisplayOptions().trackInfo;
         p.defaultValues["Timeline/ClipInfo"] =
             timelineui::DisplayOptions().clipInfo;
         p.defaultValues["Timeline/ScrollToCurrentFrame"] = true;
         p.defaultValues["Timeline/StopOnScrub"] = true;
         p.defaultValues["Timeline/FirstTrack"] = false;
         p.defaultValues["Audio/Volume"] = 1.0F;
         p.defaultValues["Audio/Mute"] = false;
         p.defaultValues["Cache/GBytes"] = static_cast<int>(totalPhysMem / 2);
         p.defaultValues["Cache/ReadAhead"] =
             timeline::PlayerCacheOptions().readAhead.value();
         p.defaultValues["Cache/ReadBehind"] =
             timeline::PlayerCacheOptions().readBehind.value();

         p.defaultValues["ImageSequence/Audio"] =
             static_cast<int>(timeline::ImageSeqAudio::Ext);
         p.defaultValues["ImageSequence/AudioFileName"] = std::string();
         p.defaultValues["ImageSequence/AudioDirectory"] = std::string();
         p.defaultValues["OTIO/Spatial"] =
             static_cast<int>(timeline::Spatial::Coordinates);
         p.defaultValues["OTIO/Compatibility"] = true;

         const timeline::PlayerOptions playerOptions;
         p.defaultValues["Performance/TimerMode"] =
             static_cast<int>(playerOptions.timerMode);
         p.defaultValues["Performance/AudioBufferFrameCount"] =
             static_cast<int>(playerOptions.audioBufferFrameCount);
         p.defaultValues["SequenceIO/ThreadCount"] = 16;

         p.defaultValues["Performance/VideoRequestCount"] = 16;
         p.defaultValues["Performance/AudioRequestCount"] = 16;
         p.defaultValues["Performance/FFmpegThreadCount"] = 0;
         p.defaultValues["Performance/FFmpegYUVToRGBConversion"] = 0;
         p.defaultValues["Performance/FFmpegColorAccuracy"] = 0;
         p.defaultValues["Performance/FFmpegHWAccel"] = 0;
         p.defaultValues["Performance/FFmpegHWDriver"] = "";

         p.defaultValues["Misc/MaxFileSequenceDigits"] = 9;

         p.defaultValues["EnvironmentMap/Sphere/SubdivisionX"] = 36;
         p.defaultValues["EnvironmentMap/Sphere/SubdivisionY"] = 36;
         p.defaultValues["EnvironmentMap/Spin"] = 1;

         Fl_Color c;
         p.defaultValues["Background/Type"] = 0;
         c = fl_rgb_color(128, 128, 128);
         p.defaultValues["Background/color1"] = static_cast<int>(c);
         c = fl_rgb_color(255, 255, 255);
         p.defaultValues["Background/color0"] = static_cast<int>(c);
         p.defaultValues["Background/CheckersSize"] = 100;

 #if defined(TLRENDER_USD)
        p.defaultValues["USD/renderWidth"] = 1024;
        p.defaultValues["USD/complexity"] = 1.f;
        p.defaultValues["USD/drawMode"] = static_cast<int>(usd::RenderOptions().drawMode);
        p.defaultValues["USD/enableLighting"] = true;
        p.defaultValues["USD/enableSceneLights"] = false;
        p.defaultValues["USD/enableSceneMaterials"] = true;
        p.defaultValues["USD/sRGB"] = true;
        p.defaultValues["USD/stageCacheByteCount"] = 32;
        p.defaultValues["USD/diskCacheByteCount"] = 0;
#endif

#if defined(TLRENDER_NDI)
        p.defaultValues["NDI/SourceIndex"] = -1;
        p.defaultValues["NDI/Preroll"] = 3;
        p.defaultValues["NDI/Audio"] = 0;
#endif

        p.defaultValues[kTextFont] = 0;
        p.defaultValues[kFontSize] = 52;

        p.defaultValues[kPenColorR] = 255;
        p.defaultValues[kPenColorG] = 255;
        p.defaultValues[kPenColorB] = 0;
        p.defaultValues[kPenColorA] = 255;

        p.defaultValues[kOldPenColorR] = 255;
        p.defaultValues[kOldPenColorG] = 0;
        p.defaultValues[kOldPenColorB] = 0;
        p.defaultValues[kOldPenColorA] = 255;

        p.defaultValues[kLaser] = false;
        p.defaultValues[kPenSize] = 10;
        p.defaultValues[kSoftBrush] = false;

        p.defaultValues[kGhostPrevious] = 15;
        p.defaultValues[kGhostNext] = 15;

        p.defaultValues[kAllFrames] = 0;

        // Image saving
        p.defaultValues["SaveImage/Annotations"] = 0;
        p.defaultValues["SaveImage/Compression"] = std::string("ZIPS");
        p.defaultValues["SaveImage/PixelType"] = std::string("Half");

        // Movie saving
        p.defaultValues["SaveMovie/Annotations"] = 0;
        p.defaultValues["SaveMovie/HardwareEncode"] = 0;
        p.defaultValues["SaveMovie/Profile"] = std::string("ProRes_4444");
        p.defaultValues["SaveMovie/Resolution"] = 0;
        p.defaultValues["SaveMovie/PixelFormat"] =
            std::string("YUVA_444P_LE10");
        p.defaultValues["SaveMovie/Preset"] = std::string("good");

        p.defaultValues["SaveMovie/AudioCodec"] = std::string("AAC");

#ifndef __EMSCRIPTEN__
        bool has_terminal = os::runningInTerminal();
#else
        bool has_terminal = false;
#endif
        std::string command = "vim"; // Use vim as default
        char* editor = fl_getenv("EDITOR");
        if (editor && file::isInPath(editor))

        {
            command = editor;
        }
        else
        {
#ifdef _WIN32
            command = "emacs.exe";
            if (!file::isInPath(command))
                command = "gvim.exe";
            if (!file::isInPath(command))
                command = "notepad++.exe";
            if (!file::isInPath(command))
                command = "notepad.exe";
#elif defined(__linux__)
            command = "emacs";
            if (!file::isInPath(command))
                command = "gvim";
            if (!file::isInPath(command))
                command = "code";
            if (!file::isInPath(command) && has_terminal)
            {
                command = "vim";
                if (!file::isInPath(command))
                    command = "nano";
            }
#elif defined(__APPLE__)
            command = "emacs";
            if (!file::isInPath(command))
                command = "code";
            if (!file::isInPath(command) && has_terminal)
            {
                command = "vim";
            }
#else
            command= "";
#endif
        }

        if (command.substr(0, 5) == "emacs" || command.substr(0, 3) == "vim" ||
            command.substr(0, 4) == "nano" || command.substr(0, 4) == "gvim" ||
            command.substr(0, 3) == "zed")
        {
            command += " +{0} '{1}'";
        }
        else if (command.substr(0, 9) == "notepad++")
        {
            command += " -n{0} '{1}'";
        }
        else if (command.substr(0, 4) == "code" ||
                 command.substr(0, 6) == "cursor")
        {
            command += " '{1}:{0}'";
        }
        else if (command.substr(0, 7) == "pycharm")
        {
            command += " --line {0} '{1}'";
        }
        else if (command.substr(0, 7) == "notepad")
        {
            command += " '{1}'";
        }

        p.defaultValues["Python/Editor"] = command;
        p.defaultValues["WebRTC/Room"] = "Unique Name";
        p.defaultValues["WebRTC/Project"] = "Unnamed";
    }

    SettingsObject::~SettingsObject() {}

    const std::vector<std::string> SettingsObject::keys() const
    {
        TLRENDER_P();
        std::vector< std::string > ret;
        ret.reserve(p.settings.size() + p.defaultValues.size());
        for (const auto& m : p.settings)
        {
            ret.push_back(m.first);
        }
        for (const auto& m : p.defaultValues)
        {
            if (std::find(ret.begin(), ret.end(), m.first) != ret.end())
                continue;
            ret.push_back(m.first);
        }
        return ret;
    }

    std::any SettingsObject::_value(const std::string& name)
    {
        TLRENDER_P();
        std_any defaultValue;
        auto i = p.settings.find(name);
        if (i != p.settings.end())
        {
            return p.settings[name];
        }

        i = p.defaultValues.find(name);
        if (i != p.defaultValues.end())
        {
            defaultValue = i->second;
        }
        return p.settings[name] = defaultValue;
    }

    std::any SettingsObject::_defaultValue(const std::string& name)
    {
        TLRENDER_P();
        auto i = p.defaultValues.find(name);
        if (i != p.defaultValues.end())
            return i->second;
        return std::any();
    }

    bool SettingsObject::hasValue(const std::string& name)
    {
        TLRENDER_P();
        auto i = p.settings.find(name);
        if (i != p.settings.end())
        {
            return true;
        }
        return false;
    }

    namespace
    {
        //! Try to convert any numeric-like std::any (bool, ints, floats,
        //! or a numeric string) to T.  Uses the pointer form of
        //! std::any_cast, which never throws.  This matters for WASM,
        //! where C++ exception catching is disabled by default.
        template < typename T > bool anyToNumber(const std::any& a, T& out)
        {
            if (!a.has_value())
                return false;
            if (auto p = std::any_cast<int>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<bool>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<unsigned>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<long>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<unsigned long>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<long long>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<unsigned long long>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<float>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<double>(&a))
                out = static_cast<T>(*p);
            else if (auto p = std::any_cast<std::string>(&a))
                out = static_cast<T>(std::strtod(p->c_str(), nullptr));
            else
                return false;
            return true;
        }

        bool anyToBool(const std::any& a, bool& out)
        {
            if (!a.has_value())
                return false;
            if (auto p = std::any_cast<bool>(&a))
            {
                out = *p;
                return true;
            }
            if (auto p = std::any_cast<std::string>(&a))
            {
                out = (*p == "true" || *p == "True" || *p == "1");
                return true;
            }
            double d = 0.0;
            if (anyToNumber<double>(a, d))
            {
                out = (d != 0.0);
                return true;
            }
            return false;
        }

        bool anyToString(const std::any& a, std::string& out)
        {
            if (auto p = std::any_cast<std::string>(&a))
            {
                out = *p;
                return true;
            }
            if (auto p = std::any_cast<const char*>(&a))
            {
                out = *p ? *p : "";
                return true;
            }
            return false;
        }
    } // namespace

    template < typename T > T SettingsObject::getValue(const std::string& name)
    {
        std::any value = _value(name);
        if (auto p = std::any_cast<T>(&value))
            return *p;
        LOG_ERROR("For " << name << " wrong type, is " << anyName(value));
        return T();
    }

    template <> std::string SettingsObject::getValue(const std::string& name)
    {
        std::string out;
        std::any value = _value(name);
        if (!anyToString(value, out))
        {
            LOG_ERROR(
                "For " << name << " should be string is " << anyName(value));
            setValue(name, out);
        }
        return out;
    }

    template <> std::any SettingsObject::getValue(const std::string& name)
    {
        return _value(name);
    }

    template <> bool SettingsObject::getValue(const std::string& name)
    {
        bool out = false;
        std_any value = _value(name);
        if (std_any_empty(value))
            return out;
        if (!anyToBool(value, out))
        {
            LOG_ERROR("For " << name << " should be bool is " << anyName(value));
            setValue(name, out);
        }
        return out;
    }

    template <> int SettingsObject::getValue(const std::string& name)
    {
        int out = 0;
        std_any value = _value(name);
        if (anyToNumber<int>(value, out))
            return out;

        value = _defaultValue(name);
        if (std_any_empty(value))
            return 0;
        if (!anyToNumber<int>(value, out))
        {
            LOG_ERROR("For " << name << " should be int is " << anyName(value));
        }
        return out;
    }

    template <> float SettingsObject::getValue(const std::string& name)
    {
        float out = 0.F;
        std_any value = _value(name);
        if (anyToNumber<float>(value, out))
            return out;

        value = _defaultValue(name);
        if (std_any_empty(value))
            return 0.F;
        if (!anyToNumber<float>(value, out))
        {
            LOG_ERROR(
                "For " << name << " should be float is " << anyName(value));
        }
        return out;
    }

    template <> double SettingsObject::getValue(const std::string& name)
    {
        double out = 0.0;
        std_any value = _value(name);
        if (anyToNumber<double>(value, out))
            return out;

        value = _defaultValue(name);
        if (std_any_empty(value))
            return 0.0;
        if (!anyToNumber<double>(value, out))
        {
            LOG_ERROR(
                "For " << name << " should be double is " << anyName(value));
        }
        return out;
    }

    //
    // Get default values
    //
    template < typename T >
    T SettingsObject::getDefaultValue(const std::string& name)
    {
        std::any value = _defaultValue(name);
        if (auto p = std::any_cast<T>(&value))
            return *p;
        LOG_ERROR("For " << name << " wrong type, is " << anyName(value));
        return T();
    }

    template <>
    std::string SettingsObject::getDefaultValue(const std::string& name)
    {
        std::string out;
        std::any value = _defaultValue(name);
        if (!anyToString(value, out))
        {
            LOG_ERROR(
                "For " << name << " should be string is " << anyName(value));
            setValue(name, out);
        }
        return out;
    }

    template <>
    std::any SettingsObject::getDefaultValue(const std::string& name)
    {
        return _defaultValue(name);
    }

    template <> bool SettingsObject::getDefaultValue(const std::string& name)
    {
        bool out = false;
        std_any value = _defaultValue(name);
        if (std_any_empty(value))
            return out;
        if (!anyToBool(value, out))
        {
            LOG_ERROR("For " << name << " should be bool is " << anyName(value));
            setDefaultValue(name, out);
        }
        return out;
    }

    template <> int SettingsObject::getDefaultValue(const std::string& name)
    {
        int out = 0;
        std_any value = _defaultValue(name);
        if (std_any_empty(value))
            return out;
        if (!anyToNumber<int>(value, out))
        {
            LOG_ERROR("For " << name << " should be int is " << anyName(value));
        }
        return out;
    }

    template <> float SettingsObject::getDefaultValue(const std::string& name)
    {
        float out = 0.F;
        std_any value = _defaultValue(name);
        if (std_any_empty(value))
            return out;
        if (!anyToNumber<float>(value, out))
        {
            LOG_ERROR(
                "For " << name << " should be float is " << anyName(value));
        }
        return out;
    }

    template <> double SettingsObject::getDefaultValue(const std::string& name)
    {
        double out = 0.0;
        std_any value = _defaultValue(name);
        if (std_any_empty(value))
            return out;
        if (!anyToNumber<double>(value, out))
        {
            LOG_ERROR(
                "For " << name << " should be double is " << anyName(value));
        }
        return out;
    }

    const std::vector<std::string>& SettingsObject::recentFiles() const
    {
        return _p->recentFiles;
    }

    const std::vector<std::string>& SettingsObject::recentHosts() const
    {
        return _p->recentHosts;
    }

    const std::vector<std::string>& SettingsObject::pythonScripts() const
    {
        return _p->pythonScripts;
    }

    const std::string SettingsObject::pythonScript(size_t index) const
    {
        if (index >= _p->pythonScripts.size())
            return "";
        return _p->pythonScripts[index];
    }

    void SettingsObject::setValue(const std::string& name, const std_any& value)
    {
        _p->settings[name] = value;
    }

    void SettingsObject::setDefaultValue(
        const std::string& name, const std_any& value)
    {
        _p->defaultValues[name] = value;
    }

    void SettingsObject::reset()
    {
        TLRENDER_P();
        p.settings.clear();
        for (auto i = p.defaultValues.begin(); i != p.defaultValues.end(); ++i)
        {
            p.settings[i->first] = i->second;
        }
        p.recentFiles.clear();
    }

    void SettingsObject::addRecentFile(const std::string& fileName)
    {
        TLRENDER_P();

        std::unordered_set<std::string> set;
        std::vector< std::string > result;

        p.recentFiles.insert(p.recentFiles.begin(), fileName);

        for (const auto& str : p.recentFiles)
        {
            fs::path filePath(str);
            if (str.substr(0, 6) == "https:" ||
                str.substr(0, 5) == "http:" ||
                str.substr(0, 5) == "file:" ||
                fs::exists(filePath))
            {
                auto path = fs::absolute(filePath);
                std::string filePath = tl::file::fromFileSystem(path);
                if (set.find(filePath) == set.end())
                {
                    set.insert(filePath);
                    result.push_back(str);
                }
            }
        }

        while (result.size() > kRecentFilesMax)
        {
            result.pop_back();
        }

        p.recentFiles = result;
    }

    void SettingsObject::addRecentHost(const std::string& fileName)
    {
        TLRENDER_P();

        std::unordered_set<std::string> set;
        std::vector< std::string > result;

        p.recentHosts.insert(p.recentHosts.begin(), fileName);

        for (const auto& str : p.recentHosts)
        {
            if (set.find(str) == set.end())
            {
                set.insert(str);
                result.push_back(str);
            }
        }

        while (result.size() > kRecentHostsMax)
        {
            result.pop_back();
        }

        p.recentHosts = result;
    }

    void SettingsObject::addPythonScript(const std::string& fileName)
    {
        TLRENDER_P();

        std::unordered_set<std::string> set;
        std::vector< std::string > result;

        p.pythonScripts.insert(p.pythonScripts.begin(), fileName);

        for (const auto& str : p.pythonScripts)
        {
            if (set.find(str) == set.end())
            {
                set.insert(str);
                result.push_back(str);
            }
        }

        while (result.size() > kRecentPythonScriptsMax)
        {
            result.pop_back();
        }

        p.pythonScripts = result;
    }
} // namespace mrv
