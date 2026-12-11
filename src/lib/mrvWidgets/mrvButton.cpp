// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>
#include <FL/names.h>

#include <iostream>

#include "mrvWidgets/mrvButton.h"

namespace mrv
{
    int fl_return_arrow(int x, int y, int w, int h) {
        int size = w; if (h<size) size = h;
        int d = (size+2)/4; if (d<3) d = 3;
        int t = (size+9)/12; if (t<1) t = 1;
        int x0 = x+(w-2*d-2*t-1)/2;
        int x1 = x0+d;
        int y0 = y+h/2;
        fl_color(FL_LIGHT3);
        fl_line(x0, y0, x1, y0+d);
        fl_yxline(x1, y0+d, y0+t, x1+d+2*t, y0-d);
        fl_yxline(x1, y0-t, y0-d);
        fl_color(fl_gray_ramp(0));
        fl_line(x0, y0, x1, y0-d);
        fl_color(FL_DARK3);
        fl_xyline(x1+1, y0-t, x1+d, y0-d, x1+d+2*t);
        return 1;
    }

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
        redraw();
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

    ReturnButton::ReturnButton(int X, int Y, int W, int H, const char* L) :
        Fl_Return_Button(X, Y, W, H, L)
    {
        default_color = color();

#if FLTK_HAVE_PEN_SUPPORT
        Fl::Pen::subscribe(this);
#endif
    }

    int ReturnButton::handle(int e)
    {
        int ret = Fl_Return_Button::handle(e);

        switch (e)
        {
        case Fl::Pen::ENTER:
        case FL_ENTER:
            default_color = color();
            if (active_r() && !value())
            {
                color(fl_lighter(default_color));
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
            color(default_color);
            return 1;
        }
        return ret;
    }

    void ReturnButton::color(Fl_Color c)
    {
        if (c != FL_BACKGROUND_COLOR && c != fl_lighter(default_color) &&
            c != FL_YELLOW)
            default_color = c;
        Fl_Button::color(c);
        redraw();
    }

    void ReturnButton::draw()
    {
        if (type() == FL_HIDDEN_BUTTON)
            return;
        Fl_Color col = value() ? selection_color() : color();
        draw_box(box(), color()); // needed to clear background on round
        if (value())
            draw_box(down_box(), col);
        int W = h();
        int dx = Fl::box_dx(box());
        if (w()/3 < W) W = w()/3;
        fl_return_arrow(x()+w()-(W+dx), y(), W, h());
        draw_label();
    }
} // namespace mrv
