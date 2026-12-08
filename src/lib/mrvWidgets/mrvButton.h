// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include <FL/Fl_Button.H>
#include <FL/Fl_Return_Button.H>

namespace mrv
{

    //! Button class that changes cursor and highlights the button when hovering over it.
    class Button : public Fl_Button
    {
        Fl_Color default_color;

    public:
        Button(int X, int Y, int W, int H, const char* L = 0);

        int handle(int e) FL_OVERRIDE;
        void draw() FL_OVERRIDE;

        void color(Fl_Color c);
        Fl_Color color() { return Fl_Button::color(); }

    protected:
        void set_cursor(Fl_Cursor);
    };

    class ReturnButton : public Fl_Return_Button
    {
    public:
        ReturnButton(int X, int Y, int W, int H, const char* L = 0) :
            Fl_Return_Button(X, Y, W, H, L)
            {
#ifndef __APPLE__
#    if FLTK_HAVE_PEN_SUPPORT
                Fl::Pen::subscribe(this);
#    endif
#endif
            }

        int handle(int e) FL_OVERRIDE;
    };

} // namespace mrv
