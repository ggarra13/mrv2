// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include <iosfwd>
#include <map>
#include <vector>
#include <string>

#include <tlUI/Style.h>

namespace mrv
{
    using namespace tl;

    class ColorSchemes
    {
    protected:
        std::string filename;
        std::string _source; // Theme text when loaded from a string (Emscripten).
        std::string remove_comments(std::string line);

    public:
        std::string name;

        struct Theme
        {
            Theme(const std::string& n) :
                name(n)
            {
            }
            Theme(const Theme& t) :
                name(t.name),
                colormaps(t.colormaps)
            {
            }

            std::string name;
            typedef std::map< int, int > colorMap;
            colorMap colormaps;
        };

        typedef std::vector< Theme > themeArray;
        themeArray themes;

        ColorSchemes();

        void setContext(const std::shared_ptr<system::Context>&);

        //! Read themes from a file (UTF-8 path and contents).
        bool read_themes(const char* file);

        //! Read themes from an in-memory UTF-8 string (used by Emscripten).
        bool read_themes_from_string(const std::string& text);

        //! Common parser for both paths.
        bool read_themes(std::istream& is);
        bool read_colors(std::istream& is, Theme& scheme);

        void apply_colors(std::string name);
        void reload_theme(std::string name);

        std::shared_ptr<tl::ui::Style> getStyle() const;
        
        void debug();

    protected:
        std::shared_ptr<ui::Style> _style; 
    };

} // namespace mrv
