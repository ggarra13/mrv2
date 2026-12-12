// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

// Original code is:
//
// Copyright © 2019 Marius Metzger (CrushedPixel)
//

#include "Polyline2D.h"

#include <cmath>

namespace tl
{
    namespace draw
    {
        using namespace Imath;

        void Polyline2D::filterPoints()
        {
            if (points.size() < 2)
            {
                return;
            }

            PointList filteredPoints;
            filteredPoints.push_back(points.front());

            for (size_t i = 1; i < points.size() - 1; i++)
            {
                const Point& p0 = filteredPoints.back();
                const Point& p1 = points[i];
                const Point tmp = p0 - p1;
                const float length = tmp.length();
                if (length <= m_width)
                    continue;
                filteredPoints.push_back(p1);
            }


            // Always add the very last point to ensure the line draws to the
            // cursor.
            // We check against the last added point to avoid duplicates if
            // the mouse hasn't moved.
            const Point& lastPoint = points.back();

            // Use a small epsilon
            if ((filteredPoints.back() - lastPoint).length() > 1e-6)
            {
                filteredPoints.push_back(lastPoint);
            }

            points = filteredPoints;
        }

        void Polyline2D::create(
            const PointList& inPoints, JointStyle jointStyle,
            EndCapStyle endCapStyle, bool catmullRomSpline, bool allowOverlap)
        {

            // Filter the nearby points
            points = inPoints;
            filterPoints();

            // create poly segments from the points
            std::vector<PolySegment<Point>> segments;
            double numPoints = static_cast<double>(points.size() - 1);
            for (size_t i = 0; i + 1 < points.size(); i++)
            {
                auto& point1 = points[i];
                auto& point2 = points[i + 1];

                // Per-endpoint half-thickness: base width × each point's own
                // pressure.  Using the same point's pressure on both sides of
                // a joint guarantees edge continuity between segments.
                float thicknessStart = std::max(m_width * point1.pressure, 1.F);
                float thicknessEnd   = std::max(m_width * point2.pressure, 1.F);

                if (point1 != point2)
                    segments.emplace_back(
                        LineSegment<Point>(point1, point2),
                        thicknessStart, thicknessEnd);
            }

            if (endCapStyle == EndCapStyle::JOINT)
            {
                // create a connecting segment from the last to the first
                // point

                auto& point1 = points[points.size() - 1];
                auto& point2 = points[0];
                float thicknessStart = std::max(m_width * point1.pressure, 1.F);
                float thicknessEnd   = std::max(m_width * point2.pressure, 1.F);

                if (point1 != point2)
                    segments.emplace_back(
                        LineSegment<Point>(point1, point2),
                        thicknessStart, thicknessEnd);
            }

            if (segments.empty())
            {
                const float w = std::max(m_width * points[0].pressure, 1.F);
                Point center = points[0];

                if (!m_softEdges)
                {
                    // Splat, create a filled circle
                    Point top = center + Point(0, -w);
                    Point bottom = center + Point(0, w);

                    createTriangleFan(
                        center, center, top, bottom, 0.5, 0.0, false);
                    createTriangleFan(
                        center, center, top, bottom, 0.5, 0.0, true);
                }
                else
                {
                    // Splat, create a square with UVs
                    Point start1 = Point(center.x - w, center.y - w);
                    Point start2 = Point(center.x + w, center.y - w);
                    Point end1 = Point(center.x + w, center.y + w);
                    Point end2 = Point(center.x - w, center.y + w);

                    V2f uvStart1 = V2f(0, 0);
                    V2f uvStart2 = V2f(1, 0);
                    V2f uvEnd1 = V2f(1, 1);
                    V2f uvEnd2 = V2f(0, 1);

                    size_t n = m_vertices.size();

                    // emit vertices
                    m_vertices.emplace_back(start1);
                    m_vertices.emplace_back(start2);
                    m_vertices.emplace_back(end1);
                    m_vertices.emplace_back(end2);

                    // emit UVs
                    m_uvs.emplace_back(uvStart1);
                    m_uvs.emplace_back(uvStart2);
                    m_uvs.emplace_back(uvEnd1);
                    m_uvs.emplace_back(uvEnd2);

                    m_tris.emplace_back(IndexTriangle(n, n + 1, n + 2));
                    m_tris.emplace_back(IndexTriangle(n + 2, n, n + 3));
                }

                return;
            }

            Point nextStart1{0, 0};
            Point nextStart2{0, 0};
            Point start1{0, 0};
            Point start2{0, 0};
            Point end1{0, 0};
            Point end2{0, 0};

            // calculate the path's global start and end points
            auto& firstSegment = segments[0];
            auto& lastSegment = segments[segments.size() - 1];

            auto pathStart1 = firstSegment.edge1.a;
            auto pathStart2 = firstSegment.edge2.a;
            auto pathEnd1 = lastSegment.edge1.b;
            auto pathEnd2 = lastSegment.edge2.b;

            // handle different end cap styles
            if (endCapStyle == EndCapStyle::SQUARE)
            {
                // extend the start/end points by half the thickness
                pathStart1 =
                    pathStart1 - firstSegment.edge1.direction() * firstSegment.thicknessStart;
                pathStart2 =
                    pathStart2 - firstSegment.edge2.direction() * firstSegment.thicknessStart;
                pathEnd1 = pathEnd1 + lastSegment.edge1.direction() * lastSegment.thicknessEnd;
                pathEnd2 = pathEnd2 + lastSegment.edge2.direction() * lastSegment.thicknessEnd;
            }
            else if (endCapStyle == EndCapStyle::ROUND)
            {
                if (m_softEdges)
                {
                    // If soft shader, we draw 3 triangles with UVs at each cap.
                    createRoundSoftCap(firstSegment, false);
                    createRoundSoftCap(lastSegment, true);
                }
                else
                {
                    // if solid shader, w draw half circle at caps
                    createTriangleFan(
                        firstSegment.center.a, firstSegment.center.a,
                        firstSegment.edge1.a, firstSegment.edge2.a, 0.5, 0.0,
                        false);
                    createTriangleFan(
                        lastSegment.center.b, lastSegment.center.b,
                        lastSegment.edge1.b, lastSegment.edge2.b, 0.5, 0.0,
                        true);
                }
            }
            else if (endCapStyle == EndCapStyle::JOINT)
            {
                // join the last (connecting) segment and the first segment
                createJoint(
                    lastSegment, firstSegment, jointStyle, pathEnd1, pathEnd2,
                    pathStart1, pathStart2, allowOverlap);
            }

            // generate mesh data for path segments
            for (size_t i = 0; i < segments.size(); i++)
            {
                auto& segment = segments[i];

                // calculate start
                if (i == 0)
                {
                    // this is the first segment
                    start1 = pathStart1;
                    start2 = pathStart2;
                }

                if (i + 1 == segments.size())
                {
                    // this is the last segment
                    end1 = pathEnd1;
                    end2 = pathEnd2;
                }
                else
                {
                    createJoint(
                        segment, segments[i + 1], jointStyle, end1, end2,
                        nextStart1, nextStart2, allowOverlap);
                }

                size_t n = m_vertices.size();

                // emit vertices
                m_vertices.emplace_back(start1);
                m_vertices.emplace_back(start2);
                m_vertices.emplace_back(end1);
                m_vertices.emplace_back(end2);

                // emit UVs
                if (m_softEdges)
                {
                    m_uvs.emplace_back(V2f(0, 0.5));
                    m_uvs.emplace_back(V2f(1, 0.5));
                    m_uvs.emplace_back(V2f(0, 0.5));
                    m_uvs.emplace_back(V2f(1, 0.5));
                }

                // Create two triangles
                m_tris.emplace_back(IndexTriangle(n, n + 1, n + 2));
                m_tris.emplace_back(IndexTriangle(n + 2, n + 1, n + 3));

                start1 = nextStart1;
                start2 = nextStart2;
            }
        }

        void Polyline2D::createJoint(
            const PolySegment<Point>& segment1,
            const PolySegment<Point>& segment2, JointStyle jointStyle,
            Point& end1, Point& end2, Point& nextStart1, Point& nextStart2,
            const bool allowOverlap)
        {
            // calculate the angle between the two line segments
            auto dir1 = segment1.center.direction();
            auto dir2 = segment2.center.direction();

            auto angle = dir1.angle(dir2);

            // wrap the angle around the 180° mark if it exceeds 90°
            // for minimum angle detection
            auto wrappedAngle = angle;
            if (wrappedAngle > tl::math::pi / 2)
            {
                wrappedAngle = tl::math::pi - wrappedAngle;
            }

            // Soft edges: stitching the quads at a joint pulls each segment's
            // inner edge back by the distance to the inner intersection.  If
            // a short segment is consumed from both ends (or the intersection
            // lies outside it), its quad folds over or collapses into a thin
            // sliver, and the mirrored/stretched UVs show up as a wrinkle.
            // So we only stitch when the inner intersection uses at most
            // half of each adjacent segment; that guarantees the two joints
            // of a segment never overlap each other.  Otherwise we keep each
            // segment's own end edges and cover the gap with soft round caps.
            // Nearly parallel inner edges (straight joints) are left alone.
            if (m_softEdges)
            {
                const bool cw = dir1.x * dir2.y - dir2.x * dir1.y < 0;
                const LineSegment<Point>& in1 =
                    cw ? segment1.edge2 : segment1.edge1;
                const LineSegment<Point>& in2 =
                    cw ? segment2.edge2 : segment2.edge1;

                double t = 0.0, u = 0.0;
                if (LineSegment<Point>::intersectionParams(in1, in2, t, u))
                {
                    constexpr double eps = 1e-6;
                    const bool innerOk = (t >= 0.5 - eps && u <= 0.5 + eps);
                    if (!innerOk)
                    {
                        end1 = segment1.edge1.b;
                        end2 = segment1.edge2.b;
                        nextStart1 = segment2.edge1.a;
                        nextStart2 = segment2.edge2.a;

                        createRoundSoftCap(segment1, true);
                        createRoundSoftCap(segment2, false);
                        return;
                    }
                }
            }

            if (jointStyle == JointStyle::MITER && wrappedAngle < miterMinAngle)
            {
                // the minimum angle for mitered joints wasn't exceeded.
                // to avoid the intersection point being extremely far out,
                // thus producing an enormous joint like a rasta on 4/20,
                // we render the joint beveled instead.
                jointStyle = JointStyle::BEVEL;

                // jointStyle = JointStyle::ROUND;  // ok, but uvs on next
                // segment don't match
            }

            if (jointStyle == JointStyle::MITER)
            {
                // calculate each edge's intersection point
                // with the next segment's central line
                Point* sec1 = nullptr;
                Point* uv1 = nullptr;
                Point* sec2 = nullptr;
                Point* uv2 = nullptr;
                LineSegment<Point>::intersection(
                    segment1.edge1, segment2.edge1, sec1, true);
                LineSegment<Point>::intersection(
                    segment1.edge2, segment2.edge2, sec2, true);

                end1 = sec1 ? *sec1 : segment1.edge1.b;
                end2 = sec2 ? *sec2 : segment1.edge2.b;

                delete sec1;
                delete sec2;

                nextStart1 = end1;
                nextStart2 = end2;
            }
            else
            {
                // joint style is either BEVEL or ROUND

                // find out which are the inner edges for this joint
                auto x1 = dir1.x;
                auto x2 = dir2.x;
                auto y1 = dir1.y;
                auto y2 = dir2.y;

                auto clockwise = x1 * y2 - x2 * y1 < 0;

                const LineSegment<Point>*inner1, *inner2, *outer1, *outer2;

                // as the normal vector is rotated counter-clockwise,
                // the first edge lies to the left
                // from the central line's perspective,
                // and the second one to the right.
                if (clockwise)
                {
                    outer1 = &segment1.edge1;
                    outer2 = &segment2.edge1;
                    inner1 = &segment1.edge2;
                    inner2 = &segment2.edge2;
                }
                else
                {
                    outer1 = &segment1.edge2;
                    outer2 = &segment2.edge2;
                    inner1 = &segment1.edge1;
                    inner2 = &segment2.edge1;
                }

                // calculate the intersection point of the inner edges
                Point* innerSecOpt = nullptr;

                LineSegment<Point>::intersection(
                    *inner1, *inner2, innerSecOpt,
                    m_softEdges? false : allowOverlap);

                // for parallel lines, simply
                // connect them directly
                auto innerSec = innerSecOpt ? *innerSecOpt : inner1->b;

                // if there's no inner intersection, flip
                // the next start position for near-180° turns
                Point innerStart;
                if (innerSecOpt)
                {
                    innerStart = innerSec;
                }
                else if (angle > tl::math::pi / 2)
                {
                    innerStart = outer1->b;
                }
                else
                {
                    innerStart = inner1->b;
                }

                if (clockwise)
                {
                    end1 = outer1->b;
                    end2 = innerSec;

                    nextStart1 = outer2->a;
                    nextStart2 = innerStart;
                }
                else
                {
                    end1 = innerSec;
                    end2 = outer1->b;

                    nextStart1 = innerStart;
                    nextStart2 = outer2->a;
                }

                // connect the intersection points according to the joint
                // style

                if (jointStyle == JointStyle::BEVEL)
                {
                    // simply connect the intersection points
                    size_t n = m_vertices.size();
                    m_vertices.emplace_back(outer1->b);
                    m_vertices.emplace_back(outer2->a);
                    m_vertices.emplace_back(innerSec);

                    if (m_softEdges)
                    {
                        float uvOuter = clockwise ? 0.0f : 1.0f;
                        float uvInner = clockwise ? 1.0f : 0.0f;

                        m_uvs.emplace_back(V2f(uvOuter, 0.5f));
                        m_uvs.emplace_back(V2f(uvOuter, 0.5f));
                        m_uvs.emplace_back(V2f(uvInner, 0.5f));
                    }

                    m_tris.emplace_back(IndexTriangle(n, n + 1, n + 2));
                }
                else if (jointStyle == JointStyle::ROUND)
                {
                    if (!innerSecOpt && m_softEdges)
                    {
                        if (angle > tl::math::pi / 2)
                        {
                            createRoundSoftCap(segment1, true);
                            createRoundSoftCap(segment2, false);
                            nextStart1 = segment2.edge1.a;
                            nextStart2 = segment2.edge2.a;
                        }
                        else
                        {
                            // simply connect the intersection points
                            size_t n = m_vertices.size();
                            m_vertices.emplace_back(outer1->b);
                            m_vertices.emplace_back(outer2->a);
                            m_vertices.emplace_back(innerSec);

                            if (m_softEdges)
                            {
                                float uvOuter = clockwise ? 0.0f : 1.0f;
                                float uvInner = clockwise ? 1.0f : 0.0f;

                                m_uvs.emplace_back(V2f(uvOuter, 0.5f));
                                m_uvs.emplace_back(V2f(uvOuter, 0.5f));
                                m_uvs.emplace_back(V2f(uvInner, 0.5f));
                            }

                            m_tris.emplace_back(IndexTriangle(n, n + 1, n + 2));
                        }
                    }
                    else
                    {
                        // draw a semicircle between the ends of the outer edges
                        float uvOuter = clockwise ? 0.0f : 1.0f;
                        float uvInner = clockwise ? 1.0f : 0.0f;

                        createTriangleFan(
                            innerSec, segment1.center.b, outer1->b, outer2->a,
                            uvInner, uvOuter, clockwise);
                    }
                }
                else
                {
                    assert(false);
                }

                delete innerSecOpt;
            }
        }

        /**
         * Creates a partial circle between two points.
         * The points must be equally far away from the origin.
         * @param vertices The vector to add vertices to.
         * @param connectTo The position to connect the triangles to.
         * @param origin The circle's origin.
         * @param start The circle's starting point.
         * @param end The circle's ending point.
         * @param clockwise Whether the circle's rotation is clockwise.
         */
        void Polyline2D::createTriangleFan(
            Point connectTo, Point origin, Point start, Point end,
            float uvConnectTo, float uvEdge, bool clockwise)
        {
            auto point1 = start - origin;
            auto point2 = end - origin;

            // calculate the angle between the two points
            auto angle1 = atan2(point1.y, point1.x);
            auto angle2 = atan2(point2.y, point2.x);

            // ensure the outer angle is calculated
            if (clockwise)
            {
                if (angle2 > angle1)
                {
                    angle2 = angle2 - 2 * tl::math::pi;
                }
            }
            else
            {
                if (angle1 > angle2)
                {
                    angle1 = angle1 - 2 * tl::math::pi;
                }
            }

            auto jointAngle = angle2 - angle1;

            // calculate the amount of triangles to use for the joint
            auto numTriangles = std::max(
                1, (int)std::floor(std::abs(jointAngle) / roundMinAngle));

            // calculate the angle of each triangle
            auto triAngle = jointAngle / numTriangles;

            size_t connectIndex = m_vertices.size();

            m_vertices.emplace_back(connectTo);

            if (m_softEdges)
                m_uvs.emplace_back(V2f(uvConnectTo, 0.5f));

            Point startPoint = start;
            Point endPoint;
            for (int t = 0; t < numTriangles; t++)
            {
                if (t + 1 == numTriangles)
                {
                    // it's the last triangle - ensure it perfectly
                    // connects to the next line
                    endPoint = end;
                }
                else
                {
                    auto rot = (t + 1) * triAngle;

                    // rotate the original point around the origin
                    endPoint.x =
                        std::cos(rot) * point1.x - std::sin(rot) * point1.y;
                    endPoint.y =
                        std::sin(rot) * point1.x + std::cos(rot) * point1.y;

                    // re-add the rotation origin to the target point
                    endPoint = endPoint + origin;
                }

                // emit the triangle
                size_t n = m_vertices.size();

                m_vertices.emplace_back(startPoint);
                m_vertices.emplace_back(endPoint);

                if (m_softEdges)
                {
                    m_uvs.emplace_back(V2f(uvEdge, 0.5f));
                    m_uvs.emplace_back(V2f(uvEdge, 0.5f));
                }

                m_tris.emplace_back(IndexTriangle(connectIndex, n, n + 1));

                startPoint = endPoint;
            }
        }

        //      +--+--+      + Polysegment points
        //      |     |      * Extended calculated points
        //      |     |
        //      +--+--+
        //      | / \ |
        //      |/   \|
        //      *-----*
        void Polyline2D::createRoundSoftCap(
            const PolySegment<Point>& segment, const bool start)
        {
            // `start=false` caps the beginning of the path (.a endpoints);
            // `start=true`  caps the end of the path   (.b endpoints).
            // Use the thickness that belongs to whichever end we're capping so
            // the cap radius matches the actual stroke width there.
            const float capThickness =
                start ? segment.thicknessEnd : segment.thicknessStart;

            auto left = segment.edge1.direction() * capThickness;
            auto right = segment.edge2.direction() * capThickness;

            Point center, edge1, edge2;
            if (!start)
            {
                left *= -1;
                right *= -1;

                edge1 = segment.edge1.a;
                edge2 = segment.edge2.a;
                center = segment.center.a;
            }
            else
            {
                edge1 = segment.edge1.b;
                edge2 = segment.edge2.b;
                center = segment.center.b;
            }

            left += edge1;
            right += edge2;

            V2f uvCenter = V2f(0.5F, 0.5F);
            V2f uvLeft = V2f(0.0F, 0.0F);
            V2f uvRight = V2f(1.0F, 0.0F);
            V2f uvEdge1 = V2f(0.0F, 0.5F);
            V2f uvEdge2 = V2f(1.0F, 0.5F);

            size_t n = m_vertices.size();

            m_vertices.emplace_back(center); // 0
            m_vertices.emplace_back(edge1);  // 1
            m_vertices.emplace_back(left);   // 2
            m_vertices.emplace_back(edge2);  // 3
            m_vertices.emplace_back(right);  // 4

            if (m_softEdges)
            {
                m_uvs.emplace_back(uvCenter);
                m_uvs.emplace_back(uvEdge1);
                m_uvs.emplace_back(uvLeft);
                m_uvs.emplace_back(uvEdge2);
                m_uvs.emplace_back(uvRight);
            }

            m_tris.emplace_back(IndexTriangle(n, n + 1, n + 2));
            m_tris.emplace_back(IndexTriangle(n, n + 2, n + 4));
            m_tris.emplace_back(IndexTriangle(n, n + 4, n + 3));
        }

    } // namespace draw

} // namespace tl
