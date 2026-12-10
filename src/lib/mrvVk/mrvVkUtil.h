// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once


#include <tlCore/Box.h>
#include <tlCore/Math.h>
#include <tlCore/Matrix.h>
#include <tlCore/Vector.h>
#include <tlCore/Mesh.h>

#include <tlTimelineVk/Render.h>

#include "tlDraw/Point.h"
#include "tlDraw/Polyline2D.h"
#include "tlDraw/Shape.h"

#include "mrvNetwork/mrvMessage.h"

namespace mrv
{
    using namespace tl;

    namespace util
    {
        //! Draw a filled rectangle with a mesh.
        inline void drawRectFilled(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const std::string& pipelineName,
            const math::Box2f& rect, const image::Color4f& color,
            VkRenderPass renderPass = VK_NULL_HANDLE)
        {
            geom::TriangleMesh2 mesh;

            mesh.v.push_back(math::Vector2f(rect.min.x, rect.min.y));
            mesh.v.push_back(math::Vector2f(rect.max.x, rect.min.y));
            mesh.v.push_back(math::Vector2f(rect.max.x, rect.max.y));
            mesh.v.push_back(math::Vector2f(rect.min.x, rect.max.y));

            // Vertex indexes start at one, zero is invalid.
            // Same winding as the triangles in drawRectOutline.
            mesh.triangles.push_back(geom::Triangle2({1, 2, 3}));
            mesh.triangles.push_back(geom::Triangle2({3, 4, 1}));

            math::Vector2i pos;

            if (renderPass)
            {
                VkRenderPass oldRenderPass = render->getRenderPass();
                render->setRenderPass(renderPass);
                render->drawMeshViewport(pipelineName, "mesh", "mesh",
                                         mesh, pos, color, false);
                render->setRenderPass(oldRenderPass);
            }
            else
            {
                render->drawMesh(pipelineName, "mesh", "mesh", "mesh",
                                 mesh, pos, color, false);
            }
        }

        //! Integer overload for convenience.
        inline void drawRectFilled(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const std::string& pipelineName,
            const math::Box2i& rect, const image::Color4f& color,
            VkRenderPass renderPass = VK_NULL_HANDLE)
        {
            drawRectFilled(
                render, pipelineName,
                math::Box2f(rect.min.x, rect.min.y, rect.w(), rect.h()),
                color, renderPass);
        }

        //! Draw a rectangle outline with a mesh.
        inline void drawRectOutline(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const std::string& pipelineName,
            const math::Box2i& rect, const
            image::Color4f& color, const float width,
            VkRenderPass renderPass = VK_NULL_HANDLE)
        {
            geom::TriangleMesh2 mesh;

            // Add the outside vertices.
            mesh.v.push_back(math::Vector2f(rect.min.x - width, rect.min.y - width));
            mesh.v.push_back(math::Vector2f(rect.max.x + width, rect.min.y - width));
            mesh.v.push_back(math::Vector2f(rect.max.x + width, rect.max.y + width));
            mesh.v.push_back(math::Vector2f(rect.min.x - width, rect.max.y + width));

            // Add the inside vertices.
            mesh.v.push_back(math::Vector2f(rect.min.x, rect.min.y));
            mesh.v.push_back(math::Vector2f(rect.max.x, rect.min.y));
            mesh.v.push_back(math::Vector2f(rect.max.x, rect.max.y));
            mesh.v.push_back(math::Vector2f(rect.min.x, rect.max.y));

            // Add the triangles. Note that vertex indexes start at one,
            // zero is invalid.
            mesh.triangles.push_back(geom::Triangle2({1, 2, 5}));
            mesh.triangles.push_back(geom::Triangle2({2, 6, 5}));
            mesh.triangles.push_back(geom::Triangle2({2, 3, 6}));
            mesh.triangles.push_back(geom::Triangle2({3, 7, 6}));
            mesh.triangles.push_back(geom::Triangle2({3, 4, 8}));
            mesh.triangles.push_back(geom::Triangle2({8, 7, 3}));
            mesh.triangles.push_back(geom::Triangle2({4, 5, 8}));
            mesh.triangles.push_back(geom::Triangle2({4, 1, 5}));

            math::Vector2i pos;

            if (renderPass)
            {
                VkRenderPass oldRenderPass = render->getRenderPass();
                render->setRenderPass(renderPass);
                render->drawMeshViewport(pipelineName, "mesh", "mesh",
                                         mesh, pos, color, false);
                render->setRenderPass(oldRenderPass);
            }
            else
            {
                render->drawMesh(pipelineName, "mesh", "mesh", "mesh",
                                 mesh, pos, color, false);
            }

        }

        //! Draw a filled circle.
        void drawFilledCircle(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const std::string& pipelineName,
            const math::Vector2i& center, const float radius,
            const image::Color4f& color, const bool soft = false);

        std::string gpuName(int index = 0);

    }  // namespace util

} // namespace mrv
