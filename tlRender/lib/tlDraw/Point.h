// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once

#include <cmath>
#include <vector>

#include <tlCore/Vector.h>

#include <Imath/ImathVec.h>

namespace tl
{
    namespace draw
    {

        /**
         * @brief A 2D Point class built on top of Imath::V2d
         *
         */
        class Point : public Imath::V2d
        {
        public:
            float pressure = 1.F;

            Point() :
                Imath::V2d(), pressure(1.F)
            {
            }

            Point(double xx, double yy, float p = 1.F) :
                Imath::V2d(xx, yy), pressure(p)
            {
            }

            Point(const Point& b) :
                Imath::V2d(b.x, b.y), pressure(b.pressure)
            {
            }

            Point(const math::Vector2f& b) :
                Imath::V2d(b.x, b.y),
                pressure(1.0)
            {
            }

            Point(const tl::math::Vector2i& b) :
                Imath::V2d(b.x, b.y),
                pressure(1.0)
            {
            }

            Point(const Imath::V2d& b) :
                Imath::V2d(b.x, b.y),
                pressure(1.0)
            {
            }

            inline bool operator==(const Point& b)
                {
                    return (x == b.x && y == b.y && pressure == b.pressure);
                }

            inline bool operator!=(const Point& b)
                {
                    return !(*this == b);
                }

            inline Point& operator=(const Imath::V2d& b)
            {
                x = b.x;
                y = b.y;
                // we don't change pressure here
                return *this;
            }

            inline Point& operator=(const Point& b)
            {
                x = b.x;
                y = b.y;
                pressure = b.pressure;
                return *this;
            }

            //! Unsigned angle between two vectors, in [0, pi].
            //! atan2 form: no NaN from acos() when rounding pushes the
            //! dot product slightly outside [-1, 1].
            inline double angle(const Point& b) const
            {
                const double c = x * b.y - y * b.x;
                return std::atan2(std::abs(c), dot(b));
            }
        };

        void to_json(nlohmann::json& json, const Point& value);

        void from_json(const nlohmann::json& json, Point& value);

        typedef std::vector< Point > PointList;
    } // namespace draw

} // namespace tl
