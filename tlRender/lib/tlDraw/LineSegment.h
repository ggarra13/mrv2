// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.
//
// Original code is:
//
// Copyright © 2019 Marius Metzger (CrushedPixel)

#pragma once

#include <cmath>

namespace tl
{

    namespace draw
    {

        template <typename Vec2> struct LineSegment
        {
            LineSegment(const Vec2& a, const Vec2& b) :
                a(a),
                b(b)
            {
            }

            LineSegment(
                const Vec2& a, const Vec2& b, const Vec2& uvA,
                const Vec2& uvB) :
                a(a),
                b(b)
            {
            }

            Vec2 a, b;
            Vec2 aUV, bUV;

            /**
             * @return A copy of the line segment, offset by the given vector.
             */
            LineSegment operator+(const Vec2& toAdd) const
            {
                return {a + toAdd, b + toAdd};
            }

            /**
             * @return A copy of the line segment, offset by the given vector.
             */
            LineSegment operator-(const Vec2& toRemove) const
            {
                return {a - toRemove, b - toRemove};
            }

            /**
             * @return The line segment's normal vector.
             */
            Vec2 normal() const
            {
                auto dir = direction();

                // return the direction vector
                // rotated by 90 degrees counter-clockwise
                return {-dir.y, dir.x};
            }

            /**
             * @return The line segment's direction vector.
             */
            Vec2 direction(bool normalized = true) const
            {
                auto vec = b - a;

                return normalized ? vec.normalized() : vec;
            }

            /**
             * Intersect the infinite lines through a and b.
             * @param t Position along a   (0 = a.a, 1 = a.b).
             * @param u Position along b   (0 = b.a, 1 = b.b).
             * @return false if the lines are parallel.
             */
            static bool intersectionParams(
                const LineSegment& a, const LineSegment& b, double& t,
                double& u)
            {
                auto r = a.direction(false);
                auto s = b.direction(false);
                auto originDist = b.a - a.a;

                auto denominator = r.cross(s);
                if (std::abs(denominator) < 1e-6 * r.length() * s.length())
                    return false;

                t = originDist.cross(s) / denominator;
                u = originDist.cross(r) / denominator;
                return true;
            }

            static void intersection(
                const LineSegment& a, const LineSegment& b, Vec2*& point,
                bool infiniteLines)
            {
                // Clear the pointers first
                point = nullptr;

                // calculate un-normalized direction vectors
                auto r = a.direction(false);
                auto s = b.direction(false);

                auto originDist = b.a - a.a;

                auto uNumerator = originDist.cross(r);
                auto denominator = r.cross(s);

                // Scale-independent parallel test.
                if (std::abs(denominator) < 1e-6 * r.length() * s.length())
                {
                    // The lines are parallel
                    return;
                }

                // solve the intersection positions
                auto u = uNumerator / denominator;
                auto t = originDist.cross(s) / denominator;

                // Small tolerance so an intersection sitting exactly on a
                // segment end doesn't flip between "hit" and "miss" frame
                // to frame due to rounding.
                constexpr double eps = 1e-6;
                if (!infiniteLines &&
                    (t < -eps || t > 1 + eps || u < -eps || u > 1 + eps))
                {
                    // the intersection lies outside of the line segments
                    return;
                }

                // calculate the intersection point
                // a.a + r * t;
                point = new Vec2(a.a + r * t);
            }
        };

    } // namespace draw

} // namespace tl
