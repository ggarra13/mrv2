

#include "mrvGL/mrvGLShape.h"
#include "mrvGL/mrvGLViewport.h"
#include "mrvGL/mrvGLViewportPrivate.h"

#include <tlCore/Color.h>


namespace mrv
{

    namespace opengl
    {
        namespace
        {
            image::Color4f idToColor(uint32_t id)   // id >= 1, 24 bits
            {
                return image::Color4f(
                    (id & 0xFF) / 255.F, ((id >> 8) & 0xFF) / 255.F,
                    ((id >> 16) & 0xFF) / 255.F, 1.F);
            }
        }

        TimelineViewport::PickResult Viewport::_pickShape(
            int mx, int my, const math::Matrix4x4f& mvp,
            const OTIO_NS::RationalTime& time,
            const std::vector<std::shared_ptr<draw::Annotation>>& annotations,
            int radius)
        {
            TLRENDER_P();
            MRV2_GL();

            PickResult none;
            if (!gl.render || !gl.lines)
                return none;

            const auto viewportSize = getViewportSize();

            gl::OffscreenBufferOptions options;
            options.colorType = image::PixelType::RGBA_U8;
            options.depth = gl::OffscreenDepth::kNone;
            options.stencil = gl::OffscreenStencil::kNone;
            if (gl::doCreate(gl.pickBuffer, viewportSize, options))
                gl.pickBuffer = gl::OffscreenBuffer::create(viewportSize,
                                                            options);

            // Index -> shape; id = index + 1 (0 is background).
            std::vector<PickResult> hits;

            // Save state the pass touches.
            const auto oldTransform = gl.render->getTransform();

            {
                gl::OffscreenBufferBinding binding(gl.pickBuffer);

                timeline::RenderOptions renderOptions;
                renderOptions.colorBuffer = image::PixelType::RGBA_U8;
                gl.render->begin(viewportSize, renderOptions);
                gl.render->setOCIOOptions(timeline::OCIOOptions());
                gl.render->setLUTOptions(timeline::LUTOptions());
                gl.render->clearViewport(image::Color4f(0.F, 0.F, 0.F, 0.F));
                glDisable(GL_DITHER);

                for (const auto& annotation : annotations)
                {
                    if (!annotation->allFrames &&
                        time.floor() != annotation->time.floor())
                        continue;   // no ghosts: they shouldn't be selectable

                    for (const auto& shape : annotation->shapes)
                    {
                        // Destructive / non-geometric shapes can't be picked.
                        if (dynamic_cast<GLErasePathShape*>(shape.get()) ||
                            dynamic_cast<GL2TextShape*>(shape.get()) ||
                            dynamic_cast<GLTextShape*>(shape.get()) ||
                            dynamic_cast<GLLinkShape*>(shape.get()) ||
                            dynamic_cast<GLVoiceOverShape*>(shape.get()) ||
                            dynamic_cast<draw::NoteShape*>(shape.get()))
                            continue;

                        hits.push_back({annotation, shape});
                        const auto color = idToColor(hits.size());

                        gl.lines->setPickColor(color);
                        gl.render->setPickColor(color);
                        gl.render->setTransform(mvp);

                        if (auto glshape = dynamic_cast<GLPathShape*>(shape.get()))
                        {
                            glshape->draw(gl.render, gl.lines);
                        }
                        else if (auto glshape = dynamic_cast<GLShape*>(shape.get()))
                        {
                            glshape->draw(gl.render, gl.lines);
                        }

                        gl.lines->setPickColor(std::nullopt);
                        gl.render->setPickColor(std::nullopt);
                    }
                }
                gl.render->end();

                // Read a (2r+1)^2 window around the cursor.
                const float scale = static_cast<float>(pixel_w()) / w();   // HiDPI
                const int cx = static_cast<int>(mx * scale);
                const int cy = viewportSize.h - 1 - static_cast<int>(my * scale);
                const int x0 = std::max(0, cx - radius);
                const int y0 = std::max(0, cy - radius);
                const int x1 = std::min(viewportSize.w - 1, cx + radius);
                const int y1 = std::min(viewportSize.h - 1, cy + radius);
                const int rw = x1 - x0 + 1, rh = y1 - y0 + 1;
                if (rw <= 0 || rh <= 0)
                {
                    gl.render->setTransform(oldTransform);
                    return none;
                }

                std::vector<uint8_t> px(rw * rh * 4);
                glPixelStorei(GL_PACK_ALIGNMENT, 1);
                glReadPixels(x0, y0, rw, rh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                CHECK_GL;

                // Nearest non-empty pixel wins; ties go to the shape drawn last (on top).
                uint32_t best = 0;
                int bestDist = std::numeric_limits<int>::max();
                for (int y = 0; y < rh; ++y)
                    for (int x = 0; x < rw; ++x)
                    {
                        const uint8_t* c = &px[(y * rw + x) * 4];
                        if (c[3] != 255) continue;
                        const uint32_t id = c[0] | (c[1] << 8) | (c[2] << 16);
                        if (id == 0 || id > hits.size()) continue;
                        const int dx = x0 + x - cx, dy = y0 + y - cy;
                        const int d = dx * dx + dy * dy;
                        if (d < bestDist || (d == bestDist && id > best))
                        {
                            bestDist = d;
                            best = id;
                        }
                    }
                gl.render->setTransform(oldTransform);
                return best ? hits[best - 1] : none;
            }
        }
    }
}
