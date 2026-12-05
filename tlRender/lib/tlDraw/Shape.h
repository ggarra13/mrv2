// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include <tlTimeline/IRender.h>

#include <tlDraw/Point.h>

#include <tlCore/Color.h>
#include <tlCore/Vector.h>
#include <tlCore/Matrix.h>

#include <FL/fl_draw.H>

#include <cmath>
#include <limits>
#include <vector>
#include <iostream>

namespace tl
{

    namespace draw
    {

        using namespace tl;

        class Shape
        {
        public:
            Shape() :
                color(0.F, 1.F, 0.F, 1.F),
                soft(false),
                laser(false),
                fade(1.0F),
                pen_size(5) {};

            virtual ~Shape() {};

            virtual void draw(const std::shared_ptr<timeline::IRender>&) {};

            virtual std::shared_ptr<Shape> clone() const = 0;   // pure, see note
        public:
            math::Matrix4x4f matrix;
            image::Color4f color;
            bool selected = false;
            bool soft;
            bool laser;
            float fade;
            float pen_size;
        };

#define TL_DRAW_CLONE(Class)                                         \
        std::shared_ptr<tl::draw::Shape> clone() const override      \
        { return std::make_shared<Class>(*this); }

        class PathShape : public Shape
        {
        public:
            PathShape() :
                Shape() {};
            virtual ~PathShape() {};

            virtual void draw(const std::shared_ptr<timeline::IRender>&) {};

            TL_DRAW_CLONE(PathShape);

            PointList pts;
        };

        class NoteShape : public Shape
        {
        public:
            NoteShape() :
                Shape() {};
            virtual ~NoteShape() {};


        public:
            Fl_Color circle_color = FL_RED;
            std::string text;
            std::string date = "Today";

            TL_DRAW_CLONE(NoteShape);
        };

        void to_json(nlohmann::json&, const Shape&);

        void from_json(const nlohmann::json&, Shape&);

        void to_json(nlohmann::json&, const PathShape&);

        void from_json(const nlohmann::json&, PathShape&);

        void to_json(nlohmann::json&, const NoteShape&);

        void from_json(const nlohmann::json&, NoteShape&);

    } // namespace draw

} // namespace tl
