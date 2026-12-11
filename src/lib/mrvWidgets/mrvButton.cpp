// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include <FL/Fl_Window.H>
#include <FL/names.h>

#include <iostream>

#include "mrvWidgets/mrvButton.h"

namespace mrv
{

    Button::Button(int X, int Y, int W, int H, const char* L) :
        Fl_Button(X, Y, W, H, L)
    {
        default_color = color();
        box(FL_FLAT_BOX);

#ifndef __APPLE__
        // On Apple, like X11, button support is automatic, as the pen driver
        // sends an FL_PUSH directly to any widget.
#    if FLTK_HAVE_PEN_SUPPORT
        Fl::Pen::subscribe(this);
#    endif
#endif
    }

    void Button::set_cursor(Fl_Cursor e)
    {
        if (top_window())
            top_window()->cursor(e);
    }

    int Button::handle(int e)
    {
        int ret = Fl_Button::handle(e);
        switch (e)
        {
        case Fl::Pen::ENTER:
        case FL_ENTER:
            if (color() != FL_YELLOW)
            {
                default_color = color();
                if (active_r() && !value())
                {
                    set_cursor(FL_CURSOR_ARROW);
                    color(fl_lighter(default_color));
                    redraw();
                }
            }
            return 1;
#ifndef _WIN32
        case Fl::Pen::TOUCH:
            if (!ret && active_r())
            {
                value(1);              // show pressed state
                redraw();
            }
            return 1;
        case Fl::Pen::DRAW:
            if (!ret && value() && !Fl::event_inside(this))
            {
                value(0);              // dragged off the button: cancel
                redraw();
            }
            return 1;
        case Fl::Pen::LIFT:
            if (!ret && value())
            {
                value(0);
                redraw();
                if (Fl::event_inside(this))
                    do_callback();     // window may be hidden here: do nothing after
            }
            return 1;
#endif
        case Fl::Pen::LEAVE:
        case FL_LEAVE:
            if (color() != FL_YELLOW)
                color(default_color);
            redraw();
            return 1;
        }
        return ret;
    }

    void Button::color(Fl_Color c)
    {
        if (c != FL_BACKGROUND_COLOR && c != fl_lighter(default_color) &&
            c != FL_YELLOW)
            default_color = c;
        Fl_Button::color(c);
    }

    void Button::draw()
    {
        if (type() == FL_HIDDEN_BUTTON)
            return;
        Fl_Color col = value() ? selection_color() : color();
        draw_box(box(), color()); // needed to clear background on round
        if (value())
            draw_box(down_box(), col);
        draw_backdrop();
        draw_label();
    }

    int ReturnButton::handle(int e)
    {
        int ret = Fl_Return_Button::handle(e);

        switch (e)
        {
        case Fl::Pen::ENTER:
        case FL_ENTER:
            return 1;
#ifndef _WIN32
        case Fl::Pen::TOUCH:
            if (!ret && active_r())
            {
                value(1);              // show pressed state
                redraw();
            }
            return 1;
        case Fl::Pen::DRAW:
            if (!ret && value() && !Fl::event_inside(this))
            {
                value(0);              // dragged off the button: cancel
                redraw();
            }
            return 1;
        case Fl::Pen::LIFT:
            if (!ret && value())
            {
                value(0);
                redraw();
                if (Fl::event_inside(this))
                    do_callback();     // window may be hidden here: do nothing after
            }
            return 1;
#endif
        case Fl::Pen::LEAVE:
        case FL_LEAVE:
            return 1;
        }
        return ret;
    }
} // namespace mrv
