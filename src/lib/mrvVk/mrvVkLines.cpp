// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.



#include "mrvVk/mrvVkShaders.h"
#include "mrvVk/mrvVkLines.h"

#include <algorithm>

#include <tlVk/Mesh.h>
#include <tlVk/Util.h>
#include <tlVk/Shader.h>

#include <tlDraw/Polyline2D.h>

#include <tlCore/Matrix.h>
#include <tlCore/Mesh.h>
#include <tlCore/Vector.h>

#include <FL/Fl_Vk_Window.H>


namespace mrv
{

    namespace vulkan
    {

        using namespace tl;

        struct Lines::Private
        {
            std::shared_ptr<vlk::Shader> softShader;
            std::shared_ptr<vlk::Shader> hardShader;
            std::shared_ptr<vlk::VBO> vbo;
            std::shared_ptr<vlk::VAO> vao;

            std::optional<image::Color4f> pickColor;
        };

        Lines::Lines(Fl_Vk_Context& vulkan_ctx, VkRenderPass renderPass) :
            _p(new Private),
            ctx(vulkan_ctx),
            m_renderPass(renderPass)
        {
        }

        Lines::~Lines() {}

        void Lines::setPickColor(const std::optional<image::Color4f>& c)
        {
            _p->pickColor = c;
        }

        void Lines::drawMesh(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const geom::TriangleMesh2& mesh,
            const image::Color4f& colorIn,
            const bool softIn,
            const std::string& pipelineName)
        {
            TLRENDER_P();

            bool enableBlending = false;
            if (colorIn.a < 0.99F)
                enableBlending = true;

            VkBlendFactor srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            VkBlendFactor dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            VkBlendFactor srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            VkBlendFactor dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;

            std::string shaderName = "hard";

            const bool soft = softIn && !p.pickColor;
            const image::Color4f& color = p.pickColor ? *p.pickColor : colorIn;

            if (soft)
            {
                enableBlending = true;
                shaderName = "soft";
            }

            if (pipelineName == "erase")
            {
                enableBlending = true;
                srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
                dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            }

            if (getRenderPass() == VK_NULL_HANDLE)
            {
                render->drawMesh("viewport", shaderName, shaderName, "mesh",
                                 mesh, math::Vector2i(0, 0), color,
                                 enableBlending,
                                 srcColorBlendFactor, dstColorBlendFactor,
                                 srcAlphaBlendFactor, dstAlphaBlendFactor);
            }
            else
            {
                VkRenderPass oldRenderPass = render->getRenderPass();
                render->setRenderPass(getRenderPass());
                render->drawMeshViewport(pipelineName, shaderName, "mesh",
                                         mesh, math::Vector2i(0, 0),
                                         color);
                render->setRenderPass(oldRenderPass);
            }
        }

        void Lines::drawLines(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const draw::PointList& pts, const image::Color4f& colorIn,
            const float width, const bool softIn,
            const draw::Polyline2D::JointStyle jointStyle,
            const draw::Polyline2D::EndCapStyle endStyle,
            const bool catmullRomSpline, const bool allowOverlap,
            const std::string& pipelineName)
        {
            TLRENDER_P();
            using namespace tl::draw;

            const bool soft = softIn && !p.pickColor;
            const image::Color4f& color = p.pickColor ? *p.pickColor : colorIn;

            Polyline2D path;
            path.setWidth(width);
            path.setSoftEdges(soft);
            path.create(
                pts, jointStyle, endStyle, catmullRomSpline, allowOverlap);

            const PointList& draw = path.getVertices();
            const Polyline2D::UVList& uvs = path.getUVs();
            const Polyline2D::TriangleList& triangles = path.getTriangles();

            geom::TriangleMesh2 mesh;

            size_t numVertices = draw.size();
            size_t numTriangles = triangles.size();
            size_t numUVs = uvs.size();

            // Verify data in debug mode
            assert(numTriangles > 0);
            assert(numVertices > 0);
            assert(numUVs == 0 || numUVs == numVertices);

            mesh.triangles.reserve(numTriangles);

            tl::vlk::VBOType vboType = vlk::VBOType::Pos2_F32;
            geom::Triangle2 triangle;
            if (numUVs > 0)
            {
                vboType = vlk::VBOType::Pos2_F32_UV_U16;
                for (size_t i = 0; i < numTriangles; ++i)
                {
                    Polyline2D::IndexTriangle t = triangles[i];
                    t += Polyline2D::IndexTriangle(1, 1, 1);
                    triangle.v[0].v = t[0];
                    triangle.v[1].v = t[1];
                    triangle.v[2].v = t[2];
                    triangle.v[0].t = t[0];
                    triangle.v[1].t = t[1];
                    triangle.v[2].t = t[2];
                    mesh.triangles.push_back(triangle);
                }
                mesh.t.reserve(numUVs);
                for (size_t i = 0; i < numUVs; ++i)
                    mesh.t.push_back(math::Vector2f(uvs[i].x, uvs[i].y));
            }
            else
            {
                for (size_t i = 0; i < numTriangles; ++i)
                {
                    Polyline2D::IndexTriangle t = triangles[i];
                    t += Polyline2D::IndexTriangle(1, 1, 1);
                    triangle.v[0].v = t[0];
                    triangle.v[1].v = t[1];
                    triangle.v[2].v = t[2];
                    mesh.triangles.push_back(triangle);
                }
            }

            mesh.v.reserve(numVertices);
            for (size_t i = 0; i < numVertices; ++i)
                mesh.v.push_back(math::Vector2f(draw[i].x, draw[i].y));

            drawMesh(render, mesh, color, soft, pipelineName);
        }

        void Lines::drawLine(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const math::Vector2i& start, const math::Vector2i& end,
            const image::Color4f& color, const float width)
        {
            using namespace tl::draw;

            std::vector< Point > line;
            line.push_back(Point(start.x, start.y));
            line.push_back(Point(end.x, end.y));

            drawLines(
                render, line, color, width, false,
                Polyline2D::JointStyle::MITER, Polyline2D::EndCapStyle::BUTT,
                false);
        }

        void Lines::drawFilledCircle(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const math::Vector2f& center, const float radius,
            const image::Color4f& colorIn, const unsigned sides)
        {
            TLRENDER_P();

            auto mesh = geom::circleFilled(center, radius, sides);
            const image::Color4f& color = p.pickColor ? *p.pickColor : colorIn;

            render->drawMeshViewport("viewport", "mesh", "mesh",
                                     mesh, math::Vector2i(0, 0),
                                     color);
        }

        void Lines::drawCircle(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const math::Vector2f& center, const float radius, const float width,
            const image::Color4f& colorIn, const bool softIn,
            const std::string& pipelineName)
        {
            drawEllipse(render, center, radius, radius, width, colorIn,
                        softIn, pipelineName);
        }

        void Lines::drawEllipse(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const math::Vector2f& center, const float radiusX,
            const float radiusY, const float width,
            const image::Color4f& colorIn, const bool softIn,
            const std::string& pipelineName)
        {
            TLRENDER_P();

            const bool soft = softIn && !p.pickColor;
            const image::Color4f& color = p.pickColor ? *p.pickColor : colorIn;

            // More segments for big shapes so they do not look faceted.
            const float maxRadius = std::max(radiusX, radiusY);
            const int triangleAmount =
                std::clamp(static_cast<int>(maxRadius / 2.F), 30, 200);
            const double twoPi = math::pi * 2.0;

            draw::PointList verts;
            verts.reserve(triangleAmount);
            for (int i = 0; i < triangleAmount; ++i)
            {
                draw::Point pt(
                    center.x + (radiusX * cos(i * twoPi / triangleAmount)),
                    center.y + (radiusY * sin(i * twoPi / triangleAmount)));
                verts.push_back(pt);
            }

            drawLines(
                render, verts, color, width, soft,
                draw::Polyline2D::JointStyle::ROUND,
                draw::Polyline2D::EndCapStyle::JOINT,
                false, false, pipelineName);
        }

        void Lines::drawCursor(
            const std::shared_ptr<timeline_vlk::Render>& render,
            const math::Vector2f& center, const float radius,
            const image::Color4f& color)
        {
            float lineWidth = 2.0;
            if (radius <= 2.0)
                lineWidth = 1.0f;
            drawCircle(render, center, radius, lineWidth, color, false);
            image::Color4f black(0.F, 0.F, 0.F, 1.F);
            if (radius > 2.0F)
                drawCircle(render, center, radius - 2.0F, 2.0, black, false);
        }

    } // namespace vulkan
} // namespace mrv
