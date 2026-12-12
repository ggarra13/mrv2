// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include <FL/Fl_Choice.H>
#include <FL/Fl_Radio_Round_Button.H>
#include <FL/Fl_Round_Button.H>

#include "mrvWidgets/mrViewer.h"


#include "mrvCore/mrvFonts.h"

#include "mrvIcons/Annotations.h"
#include "mrvIcons/HardBrush.h"
#include "mrvIcons/SoftBrush.h"

#include "mrvWidgets/mrvFunctional.h"
#include "mrvWidgets/mrvHorSlider.h"
#include "mrvWidgets/mrvButton.h"
#include "mrvWidgets/mrvCollapsibleGroup.h"
#include "mrvWidgets/mrvDoubleSpinner.h"
#include "mrvWidgets/mrvMultilineInput.h"

#include "mrvPanels/mrvAnnotationsPanel.h"
#include "mrvPanels/mrvPanelsCallbacks.h"

#include "mrvApp/mrvSettingsObject.h"

namespace
{
    const char* kModule = "fonts";
}

namespace mrv
{
    namespace panel
    {
        AnnotationsPanel::AnnotationsPanel(ViewerUI* ui) :
            PanelWidget(ui)
        {
            add_group("Annotations");

            Fl_SVG_Image* svg = MRV2_LOAD_SVG(Annotations);
            g->bind_image(svg);

            g->callback(
                [](Fl_Widget* w, void* d)
                {
                    ViewerUI* ui = static_cast< ViewerUI* >(d);
                    delete annotationsPanel;
                    annotationsPanel = nullptr;
                    ui->uiMain->fill_menu(ui->uiMenuBar);
                },
                ui);
        }

        void AnnotationsPanel::add_controls()
        {
            TLRENDER_P();

            SettingsObject* settings = App::app->settings();
            std::string prefix = tab_prefix();

            int X = g->x();
            int Y = 20;

            std_any value;
            Fl_Box* box;
            Pack* sg;
            CollapsibleGroup* cg;
            Fl_Round_Button* r;
            DoubleSpinner* d;
            Fl_Button* b;
            Button* bt;
            HorSlider* s;
            Fl_Choice* c;
            Fl_Check_Button* cb;
            Fl_Multiline_Input* mi;

            cg = new CollapsibleGroup(X, Y, g->w(), 40, _("Text"));
            b = cg->button();
            b->labelsize(14);
            b->size(b->w(), 18);
            b->callback(
                [](Fl_Widget* w, void* d)
                {
                    CollapsibleGroup* cg = static_cast<CollapsibleGroup*>(d);
                    if (cg->is_open())
                        cg->close();
                    else
                        cg->open();

                    const std::string& prefix = annotationsPanel->tab_prefix();
                    const std::string key = prefix + "Text";

                    App* app = App::ui->app;
                    auto settings = app->settings();
                    settings->setValue(key, static_cast<int>(cg->is_open()));

                    annotationsPanel->refresh();
                },
                cg);

            cg->begin();

            Fl_Group* bg = new Fl_Group(g->x(), Y + 20, g->w(), 50);
            bg->begin();

            // bg = new Fl_Group(g->x(), Y + 20, g->w(), 40);
            // bg->begin();

            auto cW = new Widget< Fl_Choice >(
                g->x() + 100, Y + 20, g->w() - 100, 20, _("Font"));
            c = cW;
            c->labelsize(12);
            c->align(FL_ALIGN_LEFT);

#ifdef OPENGL_BACKEND
            const std::vector<std::string>& fontList = fonts::list();
            for (const auto& font : fontList)
            {
                c->add(font.c_str());
            }
#endif

#ifdef VULKAN_BACKEND
            const std::vector<fs::path>& fontList = image::discoverSystemFonts();
            for (const auto& font : fontList)
            {
                auto u8 = font.filename().u8string();
                std::string fileName = std::string(u8.begin(), u8.end());
                file::Path path(fileName);
                std::string fontName = path.getBaseName() + path.getNumber() +
                                       path.getSuffix();
                c->add(fontName.c_str());
            }
#endif

#ifdef WEBGPU_BACKEND
            const std::vector<fs::path>& fontList = image::discoverSystemFonts();
            for (const auto& font : fontList)
            {
                auto u8 = font.filename().u8string();
                std::string fileName = std::string(u8.begin(), u8.end());
                file::Path path(fileName);
                std::string fontName = path.getBaseName() + path.getNumber() +
                                       path.getSuffix();
                c->add(fontName.c_str());
            }
#endif

            int numFonts = fontList.size();
            int font = settings->getValue<int>(kTextFont);
            if (font > numFonts)
                font = 0;
            c->value(font);
            c->tooltip(_("Selects the current font from the list"));
            cW->callback(
                [=, this](auto o)
                {
                    int font = o->value();
                    auto view = p.ui->uiView;
#ifdef OPENGL_BACKEND
                    auto numFonts = Fl::set_fonts("-*");
                    settings->setValue(kTextFont, font);
                    MultilineInput* w = view->getMultilineInput();
                    if (!w)
                        return;
                    if (font >= numFonts)
                        font = FL_HELVETICA;
                    int attrs = 0;
                    const char* fontName =
                        Fl::get_font_name((Fl_Font)font, &attrs);
                    w->textfont((Fl_Font)font);
                    w->redraw();
#endif

#ifdef VULKAN_BACKEND
                    settings->setValue(kTextFont, font);
                    auto w = view->getMultilineInput();
                    if (!w)
                        return;
                    const Fl_Menu_Item* item = c->mvalue();
                    std::string selectedFontName = item->label();

                    const std::vector<fs::path>& fontList = image::discoverSystemFonts();
                    if (fontList.empty())
                    {
                        LOG_ERROR("No fonts installed on this system.");
                        return;
                    }

                    fs::path out = fontList[0];

                    for (const auto& path : fontList)
                    {
                        auto u8 = path.filename().u8string();
                        std::string fileName = std::string(u8.begin(), u8.end());
                        file::Path filePath(fileName);
                        std::string fontName = filePath.getBaseName() +
                                               filePath.getNumber() +
                                               filePath.getSuffix();
                        if (selectedFontName == fontName)
                        {
                            out = path;
                            break;
                        }
                    }

                    auto u8 = out.u8string();
                    w->fontPath = std::string(u8.begin(), u8.end());
#endif
                    view->redrawWindows();
                });

            auto sV =
                new Widget< HorSlider >(X, Y + 50, g->w(), 20, _("Size:"));
            s = sV;
            s->range(8, 100);
            s->step(1);
            s->tooltip(_("Selects the current font size."));
            s->default_value(settings->getValue<int>(kFontSize));
            sV->callback(
                [=, this](auto o)
                {
                    settings->setValue(kFontSize, static_cast<int>(o->value()));
                    const auto& renderSize = p.ui->uiView->getRenderSize();
                    float pct = renderSize.h / 1024.F;
                    double pixels_per_unit = p.ui->uiView->pixels_per_unit();
#ifdef OPENGL_BACKEND
                    auto w = p.ui->uiView->getMultilineInput();
                    if (!w)
                        return;
                    int fontSize = o->value() * pct * p.ui->uiView->viewZoom()
                                   * pixels_per_unit;

                    w->textsize(fontSize);
                    w->redraw();
#endif

#ifdef VULKAN_BACKEND
                    auto w = p.ui->uiView->getMultilineInput();
                    if (!w)
                        return;
                    if (pct < 1.F) pct = 1.F;
                    int fontSize = o->value() * pct * p.ui->uiView->viewZoom()
                                   * pixels_per_unit;
                    w->fontSize = fontSize;
#endif

                    p.ui->uiView->redrawWindows();
                });

            bg->end();

            cg->end();

            std::string key = prefix + "Text";
            value = settings->getValue<std::any>(key);
            int open = std_any_empty(value) ? 1 : std_any_cast<int>(value);
            if (!open)
                cg->close();

            cg = new CollapsibleGroup(X, Y, g->w(), 65, _("Pen"));
            b = cg->button();
            b->labelsize(14);
            b->size(b->w(), 18);
            b->callback(
                [](Fl_Widget* w, void* d)
                {
                    CollapsibleGroup* cg = static_cast<CollapsibleGroup*>(d);
                    if (cg->is_open())
                        cg->close();
                    else
                        cg->open();

                    const std::string& prefix = annotationsPanel->tab_prefix();
                    const std::string key = prefix + "Pen";

                    App* app = App::ui->app;
                    auto settings = app->settings();
                    settings->setValue(key, static_cast<int>(cg->is_open()));

                    annotationsPanel->refresh();
                },
                cg);

            cg->begin();

            Fl_Group* pg = new Fl_Group(X, Y, g->w(), 30);
            pg->begin();

            auto cB = new Widget< Fl_Check_Button >(X, Y, 25, 25, _("Laser"));
            cb = cB;
            cb->labelsize(11);
            cb->tooltip(_("Makes the following annotation "
                          "disappear a second after drawn."));
            cb->value(settings->getValue<bool>(kLaser));
            cB->callback(
                [=, this](auto w)
                { settings->setValue(kLaser, static_cast<int>(w->value())); });

            b = penColor = new Fl_Button(X + 100, Y, 25, 25, _("Color:"));
            b->tooltip(_("Selects the current pen color."));
            b->box(FL_EMBOSSED_BOX);
            b->align(FL_ALIGN_LEFT);
            b->color(p.ui->uiPenColor->color());
            b->labelsize(11);
            b->callback((Fl_Callback*)set_pen_color_cb, p.ui);

            bool soft = settings->getValue<bool>(kSoftBrush);

            auto bW = new Widget< Button >(X + 170, Y, 25, 25);
            bt = hardBrush = bW;
            bt->selection_color(FL_CYAN);
            bt->down_box(FL_EMBOSSED_BOX);
            bt->box(FL_FLAT_BOX);
            bt->tooltip(_("Selects a hard brush."));
            Fl_SVG_Image* svg = MRV2_LOAD_SVG(HardBrush);
            bt->image(svg);
            if (!soft)
            {
                bt->value(1);
            }

            bW->callback(
                [=, this](auto o)
                {
                    settings->setValue(kSoftBrush, 0);
                    redraw();
                    p.ui->uiView->redrawWindows();
                });

            bt = softBrush = bW = new Widget< Button >(X + 200, Y, 25, 25);
            bt->tooltip(_("Selects a soft brush."));
            bt->selection_color(FL_CYAN);
            bt->down_box(FL_EMBOSSED_BOX);
            bt->box(FL_FLAT_BOX);
            svg = MRV2_LOAD_SVG(SoftBrush);
            bt->image(svg);
            if (soft)
            {
                bt->value(1);
            }

            bW->callback(
                [=, this](auto o)
                {
                    settings->setValue(kSoftBrush, 1);
                    redraw();
                    p.ui->uiView->redrawWindows();
                });

            pg->resizable(0);
            pg->end();

            sV = new Widget< HorSlider >(X, Y + 40, g->w(), 20, _("Pen Size:"));
            s = sV;
            s->range(1, 150);
            s->step(1);
            s->tooltip(_("Selects the current pen size."));
            s->default_value(settings->getValue<int>(kPenSize));
            sV->callback(
                [=, this](auto o)
                {
                    settings->setValue(kPenSize, static_cast<int>(o->value()));
                    p.ui->uiView->updateSelectedShape();
                    p.ui->uiView->redrawWindows();
                });

            cB = new Widget< Fl_Check_Button >(X, Y +  60, g->w(), 20 ,
                                               _("Use Tablet Pressure"));
            cb = cB;
            cb->labelsize(11);
            bool tablet = settings->getValue<bool>(kTabletPressure);
            cb->value(tablet);
            cb->tooltip(_("Pen size changes with tablet pressure."));
            cB->callback(
                [=, this](auto o)
                    {
                        settings->setValue(kTabletPressure,
                                           static_cast<int>(o->value()));
                        p.ui->uiView->updateSelectedShape();
                        p.ui->uiView->redrawWindows();
                    });

            cg->end();

            key = prefix + "Pen";
            value = settings->getValue<std::any>(key);
            open = std_any_empty(value) ? 1 : std_any_cast<int>(value);
            if (!open)
                cg->close();

            cg = new CollapsibleGroup(X, Y, g->w(), 20, _("Ghosting"));
            b = cg->button();
            b->labelsize(14);
            b->size(b->w(), 18);
            b->callback(
                [](Fl_Widget* w, void* d)
                {
                    CollapsibleGroup* cg = static_cast<CollapsibleGroup*>(d);
                    if (cg->is_open())
                        cg->close();
                    else
                        cg->open();

                    const std::string& prefix = annotationsPanel->tab_prefix();
                    const std::string key = prefix + "Ghosting";

                    App* app = App::app;
                    auto settings = app->settings();
                    settings->setValue(key, static_cast<int>(cg->is_open()));

                    annotationsPanel->refresh();
                },
                cg);

            cg->begin();

            sg = new Pack(X, Y, g->w(), 25);
            sg->type(Pack::HORIZONTAL);
            sg->spacing(5);
            sg->begin();

            box = new Fl_Box(X, Y, 120, 20, _("Previous:"));
            box->labelsize(12);
            box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

            auto dV = new Widget< DoubleSpinner >(X, 40, 50, 20);
            d = dV;
            d->range(1, 50);
            d->step(1);
            d->tooltip(_("Selects the number of fading frames previous to the "
                         "frame of the annotation."));
            d->value(settings->getValue<int>(kGhostPrevious));
            dV->callback(
                [=, this](auto w)
                {
                    settings->setValue(
                        kGhostPrevious, static_cast<int>(w->value()));
                    p.ui->uiView->setGhostPrevious(
                        static_cast<int>(w->value()));
                    p.ui->uiView->redrawWindows();
                });
            sg->end();

            sg = new Pack(X, Y, g->w(), 25);
            sg->type(Pack::HORIZONTAL);
            sg->spacing(5);
            sg->begin();

            box = new Fl_Box(X, Y, 120, 20, _("Next:"));
            box->labelsize(12);
            box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
            dV = new Widget< DoubleSpinner >(X, 60, 50, 20);
            d = dV;
            d->range(1, 50);
            d->step(1);
            d->tooltip(
                _("Selects the number of fading frames following the frame "
                  "of the annotation."));
            d->value(settings->getValue<int>(kGhostNext));
            dV->callback(
                [=, this](auto w)
                {
                    settings->setValue(
                        kGhostNext, static_cast<int>(w->value()));
                    p.ui->uiView->setGhostNext(static_cast<int>(w->value()));
                    p.ui->uiView->redrawWindows();
                });

            sg->end();

            cg->end();

            key = prefix + "Ghosting";
            value = settings->getValue<std::any>(key);
            open = std_any_empty(value) ? 1 : std_any_cast<int>(value);
            if (!open)
                cg->close();

            cg = new CollapsibleGroup(X, 20, g->w(), 20, _("Frames"));
            b = cg->button();
            b->labelsize(14);
            b->size(b->w(), 18);
            b->callback(
                [](Fl_Widget* w, void* d)
                {
                    CollapsibleGroup* cg = static_cast<CollapsibleGroup*>(d);
                    if (cg->is_open())
                        cg->close();
                    else
                        cg->open();

                    const std::string& prefix = annotationsPanel->tab_prefix();
                    const std::string key = prefix + "Frames";

                    App* app = App::ui->app;
                    auto settings = app->settings();
                    settings->setValue(key, static_cast<int>(cg->is_open()));

                    annotationsPanel->refresh();
                },
                cg);

            cg->begin();

            pg = new Fl_Group(X, 40, cg->w(), 30);
            pg->begin();

            auto rV = new Widget< Fl_Radio_Round_Button >(
                X, 40, 50, 20, _("Current"));
            r = rV;
            value = settings->getValue<std::any>(kAllFrames);
            r->tooltip(_("Makes the following annotation "
                         "show on this frame only."));
            r->value(std_any_empty(value) ? 1 : !std_any_cast< int >(value));
            rV->callback(
                [=, this](auto w) {
                    settings->setValue(
                        kAllFrames, static_cast<int>(!w->value()));
                });

            rV = new Widget< Fl_Radio_Round_Button >(
                X + 150, 40, 50, 20, _("All"));
            r = rV;
            r->tooltip(_("Makes the following annotation "
                         "show on all frames."));
            value = settings->getValue<std::any>(kAllFrames);
            r->value(std_any_empty(value) ? 0 : std_any_cast< int >(value));
            rV->callback(
                [=, this](auto w) {
                    settings->setValue(
                        kAllFrames, static_cast<int>(w->value()));
                });

            pg->end();

            cg->end();

            key = prefix + "Frames";
            value = settings->getValue<std::any>(key);
            open = std_any_empty(value) ? 1 : std_any_cast<int>(value);
            if (!open)
                cg->close();


            cg = new CollapsibleGroup(X, 20, g->w(), 20, _("Frame Note"));
            b = cg->button();
            b->labelsize(14);
            b->size(b->w(), 18);
            b->callback(
                [](Fl_Widget* w, void* d)
                {
                    CollapsibleGroup* cg = static_cast<CollapsibleGroup*>(d);
                    if (cg->is_open())
                        cg->close();
                    else
                        cg->open();

                    const std::string& prefix = annotationsPanel->tab_prefix();
                    const std::string key = prefix + "Notes";

                    App* app = App::ui->app;
                    auto settings = app->settings();
                    settings->setValue(key, static_cast<int>(cg->is_open()));

                    annotationsPanel->refresh();
                },
                cg);
            cg->begin();

            Fl_Group* ng = new Fl_Group(X, 25, cg->w(), 200);
            ng->begin();

            auto nV = new Widget<Fl_Multiline_Input>(X, 25, cg->w(), 180);
            notes = nV;
            notes->cursor_color(FL_RED);
            notes->textsize(14);
            notes->textcolor(FL_BLACK);
            notes->wrap(true);
            notes->when(FL_WHEN_CHANGED);
            nV->callback(
                [=, this](auto o)
                {
                    const std::string& text = o->value();
                    if (text.empty())
                    {
                        clear_note_annotation_cb(p.ui);
                    }
                    else
                    {
                        add_note_annotation_cb(p.ui, text);
                    }
                });
            ng->end();

            cg->end();

            key = prefix + "Notes";
            value = settings->getValue<std::any>(key);
            open = std_any_empty(value) ? 1 : std_any_cast<int>(value);
            if (!open)
                cg->close();
        }

        void AnnotationsPanel::redraw()
        {
            TLRENDER_P();
            penColor->color(p.ui->uiPenColor->color());
            penColor->redraw();

            SettingsObject* settings = App::app->settings();
            bool soft = settings->getValue<bool>(kSoftBrush);
            softBrush->value(0);
            hardBrush->value(0);
            if (soft)
            {
                softBrush->value(1);
            }
            else
            {
                hardBrush->value(1);
            }
        }

    } // namespace panel

} // namespace mrv
