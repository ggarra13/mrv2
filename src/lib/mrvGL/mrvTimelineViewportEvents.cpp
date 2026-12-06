// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include <memory>
#include <cmath>
#include <algorithm>

#include <FL/filename.H>
#include <FL/Fl_Menu_Button.H>

#include "mrvWidgets/mrViewer.h"

#include "mrvFLTK/mrvCallbacks.h"
#include "mrvFl/mrvTimelinePlayer.h"

#include "mrvWidgets/mrvHorSlider.h"
#include "mrvWidgets/mrvMultilineInput.h"

#include "mrvViewport/mrvTimelineViewport.h"

#include "mrvGL/mrvGLShape.h"

#include "mrvPanels/mrvComparePanel.h"
#include "mrvPanels/mrvPanelsCallbacks.h"

#include "mrvNetwork/mrvTCP.h"

#include "mrvApp/mrvSettingsObject.h"

#include "mrvCore/mrvColorSpaces.h"
#include "mrvCore/mrvFile.h"
#include "mrvCore/mrvHotkey.h"
#include "mrvCore/mrvUtil.h"

#include "mrvFl/mrvLaserFadeData.h"

// #define DEBUG_EVENTS

namespace
{
    const char* kModule = "view";
    const int   kCrossSize = 10;
    const float kPressure = 2.F;
} // namespace

namespace mrv
{

    namespace
    {
        inline int signbit(int num)
        {
            int sign = 0;
            if (num > 0)
                sign = 1;
            else if (num < 0)
                sign = -1;
            return sign;
        }

        bool isDrawAction(ActionMode mode)
        {
            switch(mode)
            {
            case ActionMode::kArrow:
            case ActionMode::kCircle:
            case ActionMode::kDraw:
            case ActionMode::kErase:
            case ActionMode::kFilledCircle:
            case ActionMode::kFilledRectangle:
            case ActionMode::kFilledPolygon:
            case ActionMode::kPolygon:
            case ActionMode::kRectangle:
                return true;
            default:
                return false;
            }
        }

    } // namespace


    namespace opengl
    {

        int TimelineViewport::_handleDragLeftMouseButtonShapes() noexcept
        {
            TLRENDER_P();

            draw::Point pnt(_getRasterf());

            auto player = getTimelinePlayer();
            if (!player)
                return 0;

            auto annotation = player->getAnnotation();
            if (p.actionMode != ActionMode::kScrub && !annotation)
                return 0;

            if (isDrawAction(p.actionMode) && !p.showAnnotations)
            {
                p.showAnnotations = true;
            }

            std::shared_ptr< draw::Shape > s;
            if (annotation) s = annotation->lastShape();

            math::Size2i renderSize = getRenderSize();

            ActionMode actionMode = p.actionMode;
            const float pen_size = _getPenSize();

#if FLTK_HAVE_PEN_SUPPORT
            if (actionMode == ActionMode::kDraw &&
                Fl::Pen::event_state(Fl::Pen::State::ERASER_DOWN))
            {
                auto pathShape = dynamic_cast< GLPathShape* >(s.get());
                if (pathShape)
                {
                    // The eraser tip just touched down mid-stroke: stop
                    // extending the draw path here and start a brand new
                    // freehand erase path from this same point onward.
                    // (Mirrors the freehand-erase branch of
                    // _handlePushLeftMouseButtonShapes().)
                    uint8_t r, g, b;
                    SettingsObject* settings = p.ui->app->settings();
                    int fltk_color = p.ui->uiPenColor->color();
                    Fl::get_color((Fl_Color)fltk_color, r, g, b);
                    float alpha = p.ui->uiPenOpacity->value();
                    const image::Color4f color(
                        r / 255.F, g / 255.F, b / 255.F, alpha);
                    bool softBrush = settings->getValue<bool>(kSoftBrush);

                    auto eraseShape =
                        std::make_shared< GLErasePathShape >();
                    eraseShape->drawing = false;
                    eraseShape->rectangle = false;
                    eraseShape->pen_size = pen_size * 3.5F;
                    eraseShape->color = color;
                    eraseShape->soft = softBrush;
                    eraseShape->pts.push_back(pnt);

                    float pressure = kPressure * p.pressure;
                    if (pressure <= 0.F)
                        pressure = 1.F;
                    eraseShape->pts.back().pressure = pressure;

                    annotation->push_back(eraseShape);
                    _createAnnotationShape(false); // erasing is never a laser

                    redrawWindows();
                    return 1;
                }

                // We already switched earlier in this same stroke (the
                // last shape is already a VKErasePathShape) -- just keep
                // extending it via the kErase case below.
                actionMode = ActionMode::kErase;
                _updateActionMode(actionMode);
            }
#endif

            switch (actionMode)
            {
            case ActionMode::kRectangle:
            case ActionMode::kFilledRectangle:
            {
                auto shape = dynamic_cast< GLRectangleShape* >(s.get());
                if (!shape)
                    return 0;

                float x = pnt.x;
                float y = pnt.y;

                if (Fl::event_alt())
                {
                    const float dx = x - shape->pts[0].x;
                    const float dy = y - shape->pts[0].y;
                    const float side = std::max(std::fabs(dx), std::fabs(dy));
                    x = shape->pts[0].x + (dx < 0.F ? -side : side);
                    y = shape->pts[0].y + (dy < 0.F ? -side : side);
                }

                shape->pts[1].x = x;
                shape->pts[2].x = x;
                shape->pts[2].y = y;
                shape->pts[3].y = y;

                _updateAnnotationShape();
                redrawWindows();
                return 1;
            }
            case ActionMode::kPolygon:
            case ActionMode::kFilledPolygon:
            {
                auto shape = dynamic_cast< GLPathShape* >(s.get());
                if (!shape)
                    return 0;

                auto& lastPoint = shape->pts.back();
                lastPoint = pnt;

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;
                lastPoint.pressure = pressure;


                _updateAnnotationShape();
                redrawWindows();
                return 1;
            }
            case ActionMode::kDraw:
            {
                auto shape = dynamic_cast< GLPathShape* >(s.get());
                if (!shape)
                    return 0;

                shape->pts.push_back(pnt);

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;
                shape->pts.back().pressure = pressure;

                _addAnnotationShapePoint();
                redrawWindows();
                return 1;
            }
            case ActionMode::kErase:
            {
                auto shape = dynamic_cast< GLErasePathShape* >(s.get());
                if (!shape)
                    return 0;

                if (shape->rectangle)
                {
                    shape->pts[1].x = pnt.x;
                    shape->pts[2].x = pnt.x;
                    shape->pts[2].y = pnt.y;
                    shape->pts[3].y = pnt.y;
                    shape->drawing = true;
                    _updateAnnotationShape();
                }
                else
                {
                    shape->pts.push_back(pnt);
                    float pressure = kPressure * p.pressure;
                    if (pressure <= 0.F)
                        pressure = 1.F;
                    shape->pts.back().pressure = pressure;

                    _addAnnotationShapePoint();
                }

                redrawWindows();
                return 1;
            }
            case ActionMode::kArrow:
            {
                auto shape = dynamic_cast< GLArrowShape* >(s.get());
                if (!shape)
                    return 0;

                const Imath::V2d p1 = shape->pts[0];
                const Imath::V2d lineVector = pnt - p1;
                const double lineLength = lineVector.length();

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;

                pressure = std::max(pressure, shape->pts[0].pressure);

                if (lineLength < 1e-9)
                {
                    // Degenerate arrow: collapse everything onto the start
                    // point.
                    for (int i = 1; i < 5; ++i)
                        shape->pts[i] = p1;
                }
                else
                {
                    const Imath::V2d dir(lineVector / lineLength);   // unit vector
                    const Imath::V2d perp(-dir.y, dir.x);            // unit normal

                    const double headBack = 0.2 * lineLength; // distance back from tip
                    const double headHalf = 0.1 * lineLength; // half-width of the head

                    const Imath::V2d base = pnt - dir * headBack;

                    shape->pts[1] = pnt;
                    shape->pts[2] = base + perp * headHalf;
                    shape->pts[3] = pnt;
                    shape->pts[4] = base - perp * headHalf;
                }

                for (int i = 0; i < 5; ++i)
                    shape->pts[i].pressure = pressure;

                _updateAnnotationShape();
                redrawWindows();
                return 1;
            }
            case ActionMode::kFilledCircle:
            case ActionMode::kCircle:
            {
                auto shape = dynamic_cast< GLCircleShape* >(s.get());
                if (!shape)
                    return 0;

                // Like rectangles: the ellipse is inscribed in the box
                // dragged from the press point to the current point.
                shape->center.x = (shape->start.x + pnt.x) * 0.5F;
                shape->center.y = (shape->start.y + pnt.y) * 0.5F;
                shape->radius = std::fabs(pnt.x - shape->start.x) * 0.5;
                shape->radiusY = std::fabs(pnt.y - shape->start.y) * 0.5;

                if (Fl::event_alt())
                {
                    shape->radiusY = shape->radius;
                }
                else
                {
                    shape->radiusY = std::fabs(pnt.y - shape->start.y) * 0.5;
                }

                const double minRadius = shape->pen_size / 2;
                if (shape->radius < minRadius)
                    shape->radius = minRadius;
                if (shape->radiusY < minRadius)
                    shape->radiusY = minRadius;

                _updateAnnotationShape();
                redrawWindows();
                return 1;
            }
            case ActionMode::kText:
            {
                MultilineInput* w = getMultilineInput();
                if (w)
                {
                    auto pos = math::Vector2i(p.event_x, p.event_y);
#ifdef USE_OPENGL2
                    w->pos = pos;
#else
                    w->Fl_Widget::position(pos.x, pos.y);
#endif
                    redrawWindows();
                }
                return 1;
            }
            case ActionMode::kScrub:
            case ActionMode::kVoice:
            case ActionMode::kLink:
                return 1;
            default:
                LOG_ERROR(_("Unknown action mode in ") << __FUNCTION__);
                return 0;
            }
        }

        MultilineInput* TimelineViewport::getMultilineInput() const noexcept
        {
            MultilineInput* w;
            for (int i = children(); i--;)
            {
                w = dynamic_cast< MultilineInput* >(child(i));
                if (!w)
                    continue;
                return w;
            }
            return nullptr;
        }

        int TimelineViewport::acceptMultilineInput() noexcept
        {
            TLRENDER_P();

            MultilineInput* w = getMultilineInput();
            if (!w)
                return 0;

            int ret = 0;
            const char* text = w->value();
            if (text && strlen(text) > 0)
            {
                auto player = getTimelinePlayer();
                if (!player)
                    return 0;

                auto annotation = player->getAnnotation();
                if (!annotation)
                    return 0;

                uint8_t r, g, b;
                int fltk_color = p.ui->uiPenColor->color();
                float alpha = p.ui->uiPenOpacity->value();
                Fl::get_color((Fl_Color)fltk_color, r, g, b);
                const image::Color4f color(r / 255.F, g / 255.F, b / 255.F, alpha);
                fl_font(w->textfont(), w->textsize());

#ifdef USE_OPENGL2
                auto shape = std::make_shared< GL2TextShape >();
#else
                auto shape = std::make_shared< GLTextShape >(p.fontSystem);
#endif

                draw::Point pnt(_getRasterf());
                shape->pts.push_back(pnt); // we'll change it later...

                annotation->push_back(shape);

                // Calculate offset from corner due to cross and the bottom of
                // the font.
                const math::Vector2i offset(
                    kCrossSize + 2, kCrossSize + fl_height() - fl_descent());

                shape->text = text;
                shape->color = color;

                const float pixels_unit = pixels_per_unit();

#ifdef USE_OPENGL2
                shape->font = w->textfont();
                shape->fontSize = w->textsize() / p.viewZoom * pixels_unit;

                auto pos = math::Vector2i(w->x() + offset.x, w->y() + offset.y);
                pnt = _getFocusf(pos.x, pos.y);

                // Store rotation
                float rotation = p.rotation;
                float videoRotation = p.videoRotation;

                p.rotation = 0.F;
                p.videoRotation = 0.F;
                pnt = _getRasterf(pnt.x, pnt.y);

                // Restore rotation
                p.rotation = rotation;
                p.videoRotation = videoRotation;

                // Save new shape position
                shape->pts[0].x = pnt.x;
                shape->pts[0].y = pnt.y;
#else
                shape->fontFamily = w->fontFamily;
                shape->fontSize = w->textsize() / p.viewZoom * pixels_unit;

                // @bug: this is broken on image rotations
                shape->pts[0].x += offset.x;
                shape->pts[0].y -= offset.y;
                shape->pts[0].y = -shape->pts[0].y;
#endif
                _endAnnotationShape();
                p.ui->uiUndoDraw->activate();
                ret = 1;
            }

            // Safely delete the winget.  This call removes the
            // widget from the opengl canvas too.
            Fl::delete_widget(w);
            redrawWindows();
            take_focus();
            return ret;
        }

        int TimelineViewport::_handlePushLeftMouseButtonShapes() noexcept
        {
            TLRENDER_P();

            uint8_t r, g, b;
            SettingsObject* settings = p.ui->app->settings();
            int fltk_color = p.ui->uiPenColor->color();
            Fl::get_color((Fl_Color)fltk_color, r, g, b);
            float alpha = p.ui->uiPenOpacity->value();
            const image::Color4f color(
                r / 255.F, g / 255.F, b / 255.F, alpha);
            const float pen_size = _getPenSize();

            bool laser = settings->getValue<bool>(kLaser);
            bool softBrush = settings->getValue<bool>(kSoftBrush);
            Fl_Font font =
                static_cast<Fl_Font>(settings->getValue<int>(kTextFont));

            auto player = getTimelinePlayer();
            if (!player)
                return 0;

            auto annotation = player->getAnnotation();
            bool all_frames =
                p.ui->app->settings()->getValue<bool>(kAllFrames);
            if (!annotation)
            {
                annotation = player->createAnnotation(all_frames);
                if (!annotation)
                    return 0;
            }
            else
            {
                if (annotation->allFrames != all_frames)
                {
                    std::string error;
                    if (all_frames)
                    {
                        error +=
                            _("Cannot create an annotation here for all "
                              "frames.  "
                              "A current frame annotation already "
                              "exists.");
                    }
                    else
                    {
                        error +=
                            _("Cannot create an annotation here for "
                              "current frame.  "
                              "An all frames annotation already exists.");
                    }
                    LOG_ERROR(error);
                    return 0;
                }
            }

            p.mousePos = _getFocus();
            draw::Point pnt(_getRasterf());

            ActionMode actionMode = p.actionMode;

#if FLTK_HAVE_PEN_SUPPORT
            if (Fl::Pen::event_state(Fl::Pen::State::ERASER_DOWN))
            {
                actionMode = ActionMode::kErase;
                _updateActionMode(actionMode);
            }
#endif

            switch (actionMode)
            {
            case ActionMode::kDraw:
            {
                auto shape = std::make_shared< GLPathShape >();
                shape->pen_size = pen_size;
                shape->color = color;
                shape->soft = softBrush;
                shape->laser = laser;
                shape->pts.push_back(pnt);

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;
                shape->pts.back().pressure = pressure;

                annotation->push_back(shape);
                _createAnnotationShape(laser);
                break;
            }
            case ActionMode::kErase:
            {
                auto shape = std::make_shared< GLErasePathShape >();

                if (Fl::event_alt())
                {
                    shape->drawing = true;
                    shape->rectangle = true;
                    shape->pts.push_back(pnt);
                    shape->pts.push_back(pnt);
                    shape->pts.push_back(pnt);
                    shape->pts.push_back(pnt);
                }
                else
                {
                    shape->drawing = false;
                    shape->rectangle = false;
                    shape->pen_size = pen_size * 3.5F;
                    shape->color = color;
                    shape->soft = softBrush;
                    shape->pts.push_back(pnt);

                    float pressure = kPressure * p.pressure;
                    if (pressure <= 0.F)
                        pressure = 1.F;
                    shape->pts.back().pressure = pressure;
                }

                annotation->push_back(shape);
                _createAnnotationShape(false); // not laser
                break;
            }
            case ActionMode::kArrow:
            {
                auto shape = std::make_shared< GLArrowShape >();
                shape->pen_size = pen_size;
                shape->soft = softBrush;
                shape->color = color;
                shape->laser = laser;

                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;

                for (int i = 0; i < 5; ++i)
                    shape->pts[i].pressure = pressure;


                annotation->push_back(shape);
                _createAnnotationShape(laser);
                break;
            }
            case ActionMode::kFilledPolygon:
            {
                std::shared_ptr<GLFilledPolygonShape> shape;
                if (p.lastEvent != FL_DRAG)
                {
                    shape = std::make_shared< GLFilledPolygonShape >();
                    shape->pen_size = pen_size;
                    shape->soft = false;
                    shape->color = color;
                    shape->laser = laser;
                    p.lastEvent = FL_PUSH;
                }
                else
                {
                    auto s = annotation->lastShape();
                    shape =
                        std::dynamic_pointer_cast<GLFilledPolygonShape>(s);
                    if (!shape)
                        return 0;
                }
                shape->pts.push_back(pnt);

                if (p.lastEvent == FL_PUSH)
                {
                    annotation->push_back(shape);
                    _createAnnotationShape(false);
                    p.lastEvent = FL_DRAG;
                }
                else
                {
                    _updateAnnotationShape();
                }
                redrawWindows();
                break;
            }
            case ActionMode::kPolygon:
            {
                std::shared_ptr<GLPolygonShape> shape;
                if (p.lastEvent != FL_DRAG)
                {
                    shape = std::make_shared< GLPolygonShape >();
                    shape->pen_size = pen_size;
                    shape->soft = false;
                    shape->color = color;
                    shape->laser = laser;
                    p.lastEvent = FL_PUSH;
                }
                else
                {
                    auto s = annotation->lastShape();
                    shape = std::dynamic_pointer_cast<GLPolygonShape>(s);
                    if (!shape)
                        return 0;
                }

                shape->pts.push_back(pnt);

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;
                shape->pts.back().pressure = pressure;

                if (p.lastEvent == FL_PUSH)
                {
                    annotation->push_back(shape);
                    _createAnnotationShape(false);
                    p.lastEvent = FL_DRAG;
                }
                else
                {
                    _updateAnnotationShape();
                }
                redrawWindows();
                break;
            }
            case ActionMode::kFilledCircle:
            {
                auto shape = std::make_shared< GLFilledCircleShape >();
                shape->pen_size = pen_size;
                shape->soft = softBrush;
                shape->color = color;
                shape->laser = laser;
                shape->start = _getRasterf();
                shape->center = shape->start;
                shape->radius = 0;
                shape->radiusY = 0;

                annotation->push_back(shape);
                _createAnnotationShape(laser);
                break;
            }
            case ActionMode::kCircle:
            {
                auto shape = std::make_shared< GLCircleShape >();
                shape->pen_size = pen_size;
                shape->soft = softBrush;
                shape->color = color;
                shape->laser = laser;
                shape->start = _getRasterf();
                shape->center = shape->start;
                shape->radius = 0;
                shape->radiusY = 0;

                annotation->push_back(shape);
                _createAnnotationShape(laser);
                break;
            }
            case ActionMode::kFilledRectangle:
            {
                auto shape = std::make_shared< GLFilledRectangleShape >();
                shape->pen_size = pen_size;
                shape->soft = softBrush;
                shape->color = color;
                shape->laser = laser;
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                annotation->push_back(shape);
                _createAnnotationShape(laser);
                break;
            }
            case ActionMode::kRectangle:
            {
                auto shape = std::make_shared< GLRectangleShape >();
                shape->pen_size = pen_size;
                shape->soft = softBrush;
                shape->color = color;
                shape->laser = laser;

                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);
                shape->pts.push_back(pnt);

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;

                for (int i = 0; i < 5; ++i)
                    shape->pts[i].pressure = pressure;

                annotation->push_back(shape);
                _createAnnotationShape(laser);
                break;
            }
            case ActionMode::kLink:
            {
                // --- Shape Creation (Rest of your original code) ---
                auto shape = std::make_shared< GLLinkShape >();

                shape->pen_size = 1.5F;
                shape->soft = softBrush;
                shape->color = color;
                shape->pts.push_back(pnt);

                // The L will be 5 pixels high and 3.5 pixels wide on screen.
                const float L_height_px = 5.0F;
                const float L_width_px = 3.5F;

                // Store PIXEL OFFSETS in pts[1]
                // We only need one extra point for this.
                shape->pts.push_back(draw::Point(L_width_px, L_height_px));

                if (shape->edit())
                {
                    annotation->push_back(shape);
                    _createAnnotationShape(false);
                }
                break;
            }
            case ActionMode::kText:
            {
                const auto& renderSize = getRenderSize();
                float pct = renderSize.h / 1024.F;
                auto w = getMultilineInput();

                int font_size = settings->getValue<int>(kFontSize);
                double fontSize =
                    font_size * pct * p.viewZoom / pixels_per_unit();
                math::Vector2i pos(p.event_x, p.event_y);
                if (w)
                {
                    w->take_focus();
                    w->pos = pos;
#ifdef USE_OPENGL2
                    w->textfont((Fl_Font)font);
#else
                    w->Fl_Widget::position(pos.x, pos.y);
#endif
                    w->textsize(fontSize);
                    redrawWindows();
                    return 1;
                }

                w = new MultilineInput(
                    pos.x, pos.y, 20, 30 * pct * p.viewZoom);
                w->take_focus();
#ifdef USE_OPENGL2
                w->textfont((Fl_Font)font);
#endif
                w->textsize(fontSize);
                w->textcolor(fltk_color);
                w->viewPos = p.viewPos;
                w->viewZoom = p.viewZoom;
                w->redraw();

                this->add(w);

                redrawWindows();
                return 1;
            }
            default:
                return 0;
            }
            // Create annotation menus if not there already
            App::unsaved_annotations = true;
            p.ui->uiMain->update_title_bar();
            p.ui->uiMain->fill_menu(p.ui->uiMenuBar);
            p.ui->uiUndoDraw->activate();

            return 1;
        }

        int TimelineViewport::_handleReleaseLeftMouseButtonShapes() noexcept
        {
            TLRENDER_P();

            auto annotation = p.player->getAnnotation();
            if (p.actionMode != ActionMode::kScrub && !annotation)
                return 0;

            std::shared_ptr< draw::Shape > s;
            if (annotation) s = annotation->lastShape();

            auto shape = dynamic_cast< GLErasePathShape* >(s.get());
            if (!shape)
            {
                return 0;
            }

            if (shape->rectangle)
                shape->drawing = false;

            redrawWindows();

            return 1;
        }

        void TimelineViewport::editText(
            const std::shared_ptr< draw::Shape >& s, const int index) noexcept
        {
            TLRENDER_P();

            auto player = getTimelinePlayer();
            if (!player)
                return;

            auto annotation = player->getAnnotation();
            if (!annotation)
                return;

            const auto& renderSize = getRenderSize();
            float pct = renderSize.h / 1024.F;

            const float devicePixelRatio = pixels_per_unit();

#ifdef USE_OPENGL2
            auto shape = dynamic_cast<GL2TextShape*>(s.get());
            if (!shape)
                return;

            const int fontsize =
                shape->fontSize * shape->viewZoom / devicePixelRatio;
            fl_font(shape->font, fontsize);

            const math::Vector2i offset(
                kCrossSize + 2, kCrossSize + fl_height() - fl_descent());

            math::Vector2f pos(
                shape->pts[0].x * shape->viewZoom + p.viewPos.x,
                shape->pts[0].y * shape->viewZoom + p.viewPos.y);
            pos.x = pos.x / devicePixelRatio;
            pos.y = h() - 1 - pos.y / devicePixelRatio;

            pos.x -= offset.x;
            pos.y -= offset.y;

            auto w = new MultilineInput(pos.x, pos.y, 20, 30 * pct * p.viewZoom);
            w->take_focus();
            w->textfont(shape->font);
            w->textsize(shape->fontSize);
            w->value(shape->text.c_str(), shape->text.size());
            w->recalc();
#else
            auto shape = dynamic_cast<GLTextShape*>(s.get());
            if (!shape)
                return;

            const int fontsize =
                shape->fontSize * shape->viewZoom / devicePixelRatio;
            fl_font(shape->font, fontsize);

            const math::Vector2i offset(
                kCrossSize + 2, kCrossSize + fl_height() - fl_descent());

            math::Vector2i pos(
                shape->pts[0].x + p.viewPos.x, -shape->pts[0].y - p.viewPos.y);

            pos.x -= offset.x;
            pos.y -= offset.y;

            auto w = new MultilineInput(pos.x, pos.y, 20, 30 * pct * p.viewZoom);
            w->take_focus();
            w->fontFamily = shape->fontFamily;
            w->textsize(shape->fontSize);
            w->value(shape->text.c_str(), shape->text.size());
            w->recalc();
#endif
            Fl_Color fltk_color = fl_rgb_color(
                shape->color.r * 255.F, shape->color.g * 255.F,
                shape->color.b * 255.F);
            w->textcolor(fltk_color);
            w->viewPos = p.viewPos;
            w->viewZoom = p.viewZoom;
            w->redraw();

            tcp->pushMessage("Remove Shape", index);

            annotation->remove(s);
            this->add(w);

            p.ui->uiTimeline->redraw();
            redrawWindows();
        }

    } // namespace opengl

} // namespace mrv
