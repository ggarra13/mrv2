// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include "mrvApp/mrvApp.h"

#include "mrvFl/mrvIO.h"

#include "mrvFLTK/mrvColorSchemes.h"

#include "mrvOS/mrvI8N.h"

#include <FL/Fl.H>
#include <FL/fl_draw.H>
#include <FL/fl_utf8.h>

#include <cstdio>
#include <sstream>

namespace
{
    const char* kModule = "colors";

    // Read a whole file into a string.  fl_fopen() accepts UTF-8 paths on
    // all platforms (including Windows), which std::ifstream does not.
    bool read_file(const char* file, std::string& out)
    {
        FILE* f = fl_fopen(file, "rb");
        if (!f)
            return false;

        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
            out.append(buf, n);

        const bool ok = !ferror(f);
        fclose(f);
        return ok;
    }

    void strip_line_end(std::string& line)
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
    }
}

namespace mrv
{
    using namespace tl;
    
    
    std::string ColorSchemes::remove_comments(std::string line)
    {
        size_t pos = line.find("#");
        if (pos != std::string::npos)
        {
            return line.substr(0, pos);
        }
        return line;
    }

    ColorSchemes::ColorSchemes()
    {
    }

    bool ColorSchemes::read_themes(const char* file)
    {
        std::string text;
        if (!read_file(file, text))
            return false;

        filename = file;
        _source.clear();
        return read_themes_from_string(text);
    }

    bool ColorSchemes::read_themes_from_string(const std::string& text)
    {
        if (filename.empty())
            _source = text; // remember it so reload_theme() works

        std::istringstream is(text);
        is.imbue(std::locale::classic());

        // Skip a UTF-8 byte order mark, if present.
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0)
            is.seekg(3);

        return read_themes(is);
    }

    bool ColorSchemes::read_themes(std::istream& is)
    {
        std::string line;
        while (std::getline(is, line))
        {
            strip_line_end(line);
            std::string text = remove_comments(line);

            size_t pos = text.find("theme");
            if (pos == std::string::npos)
                continue;

            // Theme name is between the first pair of double quotes.
            // '"', '{', '}' and '#' are ASCII, so byte-wise searching is
            // safe in UTF-8 (they never appear inside multibyte sequences).
            size_t q1 = text.find('"', pos);
            if (q1 == std::string::npos)
                continue; // malformed "theme" line, ignore

            size_t q2 = text.find('"', q1 + 1);
            if (q2 == std::string::npos)
                q2 = text.size();

            themes.push_back(Theme(text.substr(q1 + 1, q2 - q1 - 1)));

            // Find the opening brace, which may be on the same line.
            bool found = (q2 < text.size() &&
                          text.find('{', q2 + 1) != std::string::npos);
            while (!found && std::getline(is, line))
            {
                found = remove_comments(line).find('{') != std::string::npos;
            }
            if (!found)
                return false;

            if (!read_colors(is, themes.back()))
                return false;
        }
        return true;
    }

    bool ColorSchemes::read_colors(std::istream& is, Theme& theme)
    {
        std::string line;
        while (std::getline(is, line))
        {
            strip_line_end(line);
            std::string text = remove_comments(line);

            if (text.find('}') != std::string::npos)
                break;

            std::istringstream ls(text);
            ls.imbue(std::locale::classic());

            std::string cmap;
            int idx, ri, gi, bi;
            if (!(ls >> cmap >> idx >> ri >> gi >> bi))
                continue;

            auto clamp = [](int v)
            { return (uchar)(v < 0 ? 0 : (v > 255 ? 255 : v)); };

            Fl_Color c = fl_rgb_color(clamp(ri), clamp(gi), clamp(bi));
            theme.colormaps.insert(std::make_pair(idx, c));
        }
        return true;
    }

    void ColorSchemes::reload_theme(std::string t)
    {
        themes.clear();
        if (!filename.empty())
            read_themes(filename.c_str());
        else if (!_source.empty())
            read_themes_from_string(_source);
        apply_colors(t);
    }

    void ColorSchemes::apply_colors(std::string n)
    {

        for (auto& s : themes)
        {
            if (s.name == _("Default") || s.name == "Default")
            {
                for (auto& c : s.colormaps)
                {
                    Fl::set_color(c.first, Fl_Color(c.second));
                }
            }
        }

        for (auto& s : themes)
        {
            if (s.name == n)
            {
                name = n;
                for (auto& c : s.colormaps)
                {
                    Fl::set_color(c.first, Fl_Color(c.second));
                }
            }
        }
        Fl::set_color(FL_FREE_COLOR, 0, 0, 0, 80);

        if (name == "Black" || name == "Shake")
        {
#ifndef __EMSCRIPTEN__
            const auto& colorRoles = ui::defaultColorRoles();
            _style->setColorRoles(colorRoles);
#endif
            return;
        }
        
        float r, g, b;
        uint8_t ur, ug, ub;
        Fl_Color darker = fl_darker(FL_BACKGROUND_COLOR);
        Fl::get_color(darker, ur, ug, ub);
        r = ur / 255.F;
        g = ug / 255.F;
        b = ub / 255.F;

#ifndef __EMSCRIPTEN__
        image::Color4f windowColor(r, g, b);
        _style->setColorRole(ui::ColorRole::Window, windowColor);
        
        image::Color4f textColor(0.F, 0.F, 0.F);
        _style->setColorRole(ui::ColorRole::TextDisabled, textColor);
#endif
        
    }

    void ColorSchemes::debug()
    {
        char buf[16];
        for (int i = 0; i < 256; ++i)
        {
            Fl_Color c = Fl::get_color(i);
            snprintf(buf, 16, "%08x", c);
        }
    }

    void
    ColorSchemes::setContext(const std::shared_ptr<system::Context>& context)
    {
        if (!_style)
            _style = ui::Style::create(context);
    }
    
    std::shared_ptr<ui::Style> ColorSchemes::getStyle() const
    {
        return _style;
    }
    
} // namespace mrv
