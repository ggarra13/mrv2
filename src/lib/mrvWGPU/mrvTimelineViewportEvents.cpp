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
#include "mrvFl/mrvLaserFadeData.h"
#include "mrvFl/mrvTimelinePlayer.h"

#include "mrvWidgets/mrvHorSlider.h"

#include "mrvViewport/mrvTimelineViewport.h"

#include "mrvWGPU/mrvWGPUShape.h"

#include "mrvPanels/mrvComparePanel.h"
#include "mrvPanels/mrvPanelsCallbacks.h"

#include "mrvNetwork/mrvTCP.h"

#include "mrvApp/mrvSettingsObject.h"

#include "mrvCore/mrvColorSpaces.h"
#include "mrvCore/mrvFile.h"
#include "mrvCore/mrvHotkey.h"
#include "mrvCore/mrvUtil.h"

#include "mrvFl/mrvIO.h"

// #define DEBUG_EVENTS

namespace
{
    const char* kModule = "view";
    const float kPressure = 2.0F;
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


    namespace webgpu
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
                auto pathShape = dynamic_cast< WGPUPathShape* >(s.get());
                if (pathShape)
                {
                    // The eraser tip just touched down mid-stroke: stop
                    // extending the draw path here and start a brand new
                    // freehand erase path from this same point onward.
                    // (Mirrors the freehand-erase branch of
                    // _handlePushLeftMouseButtonShapes().)
                    uint8_t r, g, b;
                    SettingsObject* settings = p.ui->app->settings();
                    uint32_t fltk_color = p.ui->uiPenColor->color();
                    Fl::get_color((Fl_Color)fltk_color, r, g, b);
                    float alpha = p.ui->uiPenOpacity->value();
                    const image::Color4f color(
                        r / 255.F, g / 255.F, b / 255.F, alpha);
                    bool softBrush = settings->getValue<bool>(kSoftBrush);

                    auto eraseShape =
                        std::make_shared< WGPUErasePathShape >();
                    eraseShape->drawing = false;
                    eraseShape->rectangle = false;
                    eraseShape->pen_size = pen_size;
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
                // last shape is already a WGPUErasePathShape) -- just keep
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
                auto shape = dynamic_cast< WGPURectangleShape* >(s.get());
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
                auto shape = dynamic_cast< WGPUPathShape* >(s.get());
                if (!shape)
                    return 0;

                auto& lastPoint = shape->pts.back();
                lastPoint = pnt;

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;
                shape->pts.back().pressure = pressure;


                _updateAnnotationShape();
                redrawWindows();
                return 1;
            }
            case ActionMode::kDraw:
            {
                auto shape = dynamic_cast< WGPUPathShape* >(s.get());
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
                auto shape = dynamic_cast< WGPUErasePathShape* >(s.get());
                if (!shape)
                    return 0;

                if (shape->rectangle)
                {
                    shape->pts[1].x = pnt.x;
                    shape->pts[2].x = pnt.x;
                    shape->pts[2].y = pnt.y;
                    shape->pts[3].y = pnt.y;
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
                auto shape = dynamic_cast< WGPUArrowShape* >(s.get());
                if (!shape)
                    return 0;

                const Imath::V2d p1 = shape->pts[0];
                const Imath::V2d lineVector = pnt - p1;
                const double lineLength = lineVector.length();

                float pressure = kPressure * p.pressure;
                if (pressure <= 0.F)
                    pressure = 1.F;

                // The whole arrow shares one pressure, and the pen pressure
                // ramps down to ~0 just before the pen lifts.  Keep the
                // highest pressure seen during the stroke (stored in
                // pts[0]) so the last drag events do not thin the arrow.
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
                auto shape = dynamic_cast< WGPUCircleShape* >(s.get());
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
                auto w = getMultilineInput();
                if (w)
                {
                    auto pos = _getRasterf();
                    w->pts[0] = pos;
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

        std::shared_ptr<WGPUTextShape> TimelineViewport::getMultilineInput() const noexcept
        {
            return _p->multilineText;
        }

        int TimelineViewport::acceptMultilineInput() noexcept
        {
            TLRENDER_P();

            Fl::event_dispatch(nullptr);

            auto player = getTimelinePlayer();
            if (!player)
                return 0;

            auto annotation = player->getAnnotation();
            if (!annotation)
                return 0;

            uint8_t r, g, b;
            uint32_t fltk_color = p.ui->uiPenColor->color();
            float alpha = p.ui->uiPenOpacity->value();
            Fl::get_color((Fl_Color)fltk_color, r, g, b);
            const image::Color4f color(r / 255.F, g / 255.F, b / 255.F, alpha);

            auto shape = getMultilineInput();
            if (!shape)
                return 0;

            shape->editing = false;

            p.multilineText.reset();

            const float pixels_unit = pixels_per_unit();
            _endAnnotationShape();
            p.ui->uiUndoDraw->activate();

            // Update the windows properly for NDI
            redrawWindows();
            Fl::flush();
            redrawWindows();

            take_focus();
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

            auto shape = dynamic_cast< WGPUErasePathShape* >(s.get());
            if (!shape)
                return 0;

            if (shape->rectangle)
                shape->drawing = false;

            redrawWindows();

            return 1;
        }

        int TimelineViewport::_handlePushLeftMouseButtonShapes() noexcept
        {
            TLRENDER_P();

            auto player = getTimelinePlayer();
            if (!player)
                return 0;

            uint8_t r, g, b;
            SettingsObject* settings = p.ui->app->settings();
            uint32_t fltk_color = p.ui->uiPenColor->color();

            Fl::get_color((Fl_Color)fltk_color, r, g, b);
            float alpha = p.ui->uiPenOpacity->value();
            const image::Color4f color(
                r / 255.F, g / 255.F, b / 255.F, alpha);

            bool laser = settings->getValue<bool>(kLaser);
            bool softBrush = settings->getValue<bool>(kSoftBrush);
            int font = settings->getValue<int>(kTextFont);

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
            if (actionMode == ActionMode::kDraw &&
                Fl::Pen::event_state(Fl::Pen::State::ERASER_DOWN))
            {
                // The stylus touched down with its eraser tip while the
                // Draw tool was active -- start erasing right away
                // instead of drawing. Reuses the freehand-erase branch
                // of the kErase case below.
                actionMode = ActionMode::kErase;
                _updateActionMode(actionMode);
            }
#endif

            const float pen_size = _getPenSize();

            switch (actionMode)
            {
            case ActionMode::kDraw:
            {
                auto shape = std::make_shared< WGPUPathShape >();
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
                auto shape = std::make_shared< WGPUErasePathShape >();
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
                auto shape = std::make_shared< WGPUArrowShape >();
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
                std::shared_ptr<WGPUFilledPolygonShape> shape;
                if (p.lastEvent != FL_DRAG)
                {
                    shape = std::make_shared< WGPUFilledPolygonShape >();
                    shape->pen_size = pen_size;
                    shape->soft = false;
                    shape->color = color;
                    shape->laser = laser;
                    shape->pts.push_back(pnt);
                    p.lastEvent = FL_PUSH;
                }
                else
                {
                    auto s = annotation->lastShape();
                    shape =
                        std::dynamic_pointer_cast<WGPUFilledPolygonShape>(s);
                    if (!shape)
                        return 0;
                    shape->pts.push_back(pnt);
                }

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
                break;
            }
            case ActionMode::kPolygon:
            {
                std::shared_ptr<WGPUPolygonShape> shape;
                if (p.lastEvent != FL_DRAG)
                {
                    shape = std::make_shared< WGPUPolygonShape >();
                    shape->pen_size = pen_size;
                    shape->soft = false;
                    shape->color = color;
                    shape->laser = laser;
                    p.lastEvent = FL_PUSH;
                }
                else
                {
                    auto s = annotation->lastShape();
                    shape = std::dynamic_pointer_cast<WGPUPolygonShape>(s);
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
                break;
            }
            case ActionMode::kFilledCircle:
            {
                auto shape = std::make_shared< WGPUFilledCircleShape >();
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
                auto shape = std::make_shared< WGPUCircleShape >();
                shape->pen_size = pen_size;
                shape->soft = softBrush;
                shape->color = color;
                shape->laser = laser;
                shape->center = _getRasterf();
                shape->radius = 0;

                annotation->push_back(shape);
                _createAnnotationShape(laser);
                break;
            }
            case ActionMode::kFilledRectangle:
            {
                auto shape = std::make_shared< WGPUFilledRectangleShape >();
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
                auto shape = std::make_shared< WGPURectangleShape >();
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
                {
                    shape->pts[i].pressure = pressure;
                }

                annotation->push_back(shape);
                _createAnnotationShape(laser);
                break;
            }
            case ActionMode::kLink:
            {

                // --- Shape Creation (Rest of your original code) ---
                auto shape = std::make_shared< WGPULinkShape >();

                shape->pen_size = 1.5;
                shape->soft = softBrush;
                shape->color = color;
                shape->pts.push_back(pnt);

                // // The L will be 5 pixels high and 3.5 pixels wide on screen.
                const float L_height_px = 5.0F;
                const float L_width_px = 3.5F;

                // // Store PIXEL OFFSETS in pts[1]
                // // We only need one extra point for this.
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
                auto shape = getMultilineInput();

                double pixels_unit = pixels_per_unit();
                double pct = renderSize.h / 1024.F;
                if (pct < 1.0) pct = 1.0;
                int font_size = settings->getValue<int>(kFontSize);
                double fontSize = font_size * pct * pixels_unit;
                math::Vector2f pos(_getRasterf());
                if (shape)
                {
                    shape->pts[0] = pos;
                    shape->fontSize = fontSize;
                    redrawWindows();
                    return 1;
                }

                const std::vector<fs::path>& fontList =
                    image::discoverSystemFonts();
                p.multilineText = std::make_shared<WGPUTextShape>();
                shape = p.multilineText;

                shape->fontSystem = p.fontSystem;
                fs::path fontPath = fontList[(unsigned)font];
                shape->fontPath = tl::file::fromFileSystem(fontPath);
                shape->fontSize = fontSize;

                shape->pts.push_back(pos);
                shape->editing = true;
                shape->color = color;

                annotation->push_back(shape);
                take_focus();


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

            auto shape = dynamic_cast<WGPUTextShape*>(s.get());
            if (!shape)
                return;

            shape->editing = true;
            p.multilineText = std::dynamic_pointer_cast<WGPUTextShape>(s);
#ifdef MRV2_NETWORK
            tcp->pushMessage("Remove Shape", index);
#endif
            redrawWindows();
        }


    } // namespace webgpu

} // namespace mrv
