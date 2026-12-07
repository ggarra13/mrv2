

#include "mrvWGPU/mrvWGPUShape.h"
#include "mrvWGPU/mrvWGPUViewport.h"
#include "mrvWGPU/mrvWGPUViewportPrivate.h"

#include <tlCore/Color.h>


namespace mrv
{
    namespace webgpu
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

        static void pickShapePoll_cb(void* data)
        {
            static_cast<Viewport*>(data)->pickShapePoll();
        }

        void Viewport::pickShapePoll()
        {
            TLRENDER_P();
            MRV2_WGPU();
            if (!wgpu.pickShape || !wgpu.pendingPick)
            {
                std::cerr << "early return" << std::endl;
                return;
            }

            void* data = nullptr;
            if (!wgpu.pickBuffer->getLatestReadPixels(data) || !data)
            {
                std::cerr << "no data yet" << std::endl;
                Fl::repeat_timeout(0.0, pickShapePoll_cb, this);
                return;                      // not mapped yet, try next tick
            }

            const auto& t = *wgpu.pendingPick;
            const uint8_t* px = static_cast<const uint8_t*>(data);

            uint32_t best = 0;
            int bestDist = std::numeric_limits<int>::max();
            for (int y = 0; y < t.rh; ++y)
                for (int x = 0; x < t.rw; ++x)
                {
                    const uint8_t* c = &px[(y * t.rw + x) * 4];   // see padding note
                    if (c[3] != 255) continue;
                    const uint32_t id = c[0] | (c[1] << 8) | (c[2] << 16);
                    if (id == 0 || id > t.hits.size()) continue;
                    const int dx = t.x0 + x - t.cx, dy = t.y0 + y - t.cy;
                    const int d = dx * dx + dy * dy;
                    if (d < bestDist || (d == bestDist && id > best))
                    { bestDist = d; best = id; }
                }

            std::cerr << "got best " << best << std::endl;
            PickResult result = best ? t.hits[best - 1] : PickResult();
            wgpu.pendingPick.reset();
            wgpu.pickPending = false;
            wgpu.pickShape = false;

            if (result.shape)
            {
                p.activeCorner = -1;
                p.selectedShape = result.shape;
                p.beforeShape = p.selectedShape->clone();
            }
            else
            {
                p.selectedShape.reset();
                p.beforeShape.reset();
            }
        }


        TimelineViewport::PickResult Viewport::_pickShape(
            int mx, int my, const math::Matrix4x4f& mvp,
            const OTIO_NS::RationalTime& time,
            const std::vector<std::shared_ptr<draw::Annotation>>& annotations,
            int radius)
        {
            TLRENDER_P();
            MRV2_WGPU();

            PickResult none;
            if (!wgpu.render || !wgpu.lines)
                return none;

            const auto viewportSize = getViewportSize();

            // Pickable shapes first, so we know which one is the last pass.
            std::vector<PickResult> hits;
            for (const auto& annotation : annotations)
            {
                if (!annotation->allFrames &&
                    time.floor() != annotation->time.floor())
                    continue;
                for (const auto& shape : annotation->shapes)
                {
                    if (dynamic_cast<WGPUErasePathShape*>(shape.get()) ||
                        dynamic_cast<WGPUTextShape*>(shape.get()) ||
                        dynamic_cast<WGPULinkShape*>(shape.get()) ||
                        dynamic_cast<draw::NoteShape*>(shape.get()))
                        continue;
                    if (dynamic_cast<WGPUShape*>(shape.get()))   // WGPUPathShape included if it derives from it
                        hits.push_back({annotation, shape});
                }
            }
            if (hits.empty())
                return none;

            // Cursor window (same as Vulkan).
            const float scale = static_cast<float>(pixel_w()) / w();
            const int cx = static_cast<int>(mx * scale);
            const int cy = viewportSize.h - 1 - static_cast<int>(my * scale);
            const int x0 = std::max(0, cx - radius);
            const int y0 = std::max(0, cy - radius);
            const int x1 = std::min(viewportSize.w - 1, cx + radius);
            const int y1 = std::min(viewportSize.h - 1, cy + radius);
            const int rw = x1 - x0 + 1, rh = y1 - y0 + 1;
            if (rw <= 0 || rh <= 0)
                return none;

            wgpu::OffscreenBufferOptions options;
            options.colorType = image::PixelType::RGBA_U8;
            options.depth = wgpu::OffscreenDepth::kNone;
            options.stencil = wgpu::OffscreenStencil::kNone;
            options.clear = true;
            options.clearColor = image::Color4f(0.F, 0.F, 0.F, 0.F);
            options.pbo = true;
            if (wgpu::doCreate(wgpu.pickBuffer, viewportSize, options))
                wgpu.pickBuffer = wgpu::OffscreenBuffer::create(ctx, viewportSize, options);

            const auto oldTransform = wgpu.render->getTransform();
            const std::string pipelineGroup = "pick";

            for (size_t i = 0; i < hits.size(); ++i)
            {
                const bool first = (i == 0);
                const bool last = (i + 1 == hits.size());

                WGPUCommandEncoderDescriptor encoderDesc = {};
                encoderDesc.label = {"Pick Encoder", WGPU_STRLEN};
                WGPUCommandEncoder cmd =
                    wgpuDeviceCreateCommandEncoder(ctx.device, &encoderDesc);

                timeline::RenderOptions renderOptions;
                renderOptions.vaoSize = 16 * memory::megabyte;
                renderOptions.colorBuffer = image::PixelType::RGBA_U8;
                renderOptions.glyphTexture = false;
                // Only the first pass may clear; later ones must keep earlier ids.
                // Adjust to however your beginPass picks LoadOp::Clear vs Load.
                renderOptions.clear = first;

                wgpu.render->beginPass(cmd, wgpu.pickBuffer, viewportSize,
                                       renderOptions, pipelineGroup, first);
                wgpu.render->setTransform(mvp);
                if (first) wgpu.render->beginRenderPass();
                else       wgpu.render->beginLoadRenderPass();

                const auto color = idToColor(i + 1);
                wgpu.lines->setPickColor(color);
                wgpu.render->setPickColor(color);

                if (auto s = dynamic_cast<WGPUPathShape*>(hits[i].shape.get()))
                    s->draw(wgpu.render, wgpu.lines);
                else if (auto s = dynamic_cast<WGPUShape*>(hits[i].shape.get()))
                    s->draw(wgpu.render, wgpu.lines);

                wgpu.lines->setPickColor(std::nullopt);
                wgpu.render->setPickColor(std::nullopt);

                wgpu.render->endRenderPass();
                wgpu.render->endPass();

                if (last)
                {
                    wgpu.pickBuffer->readPixels(cmd, x0, y0, rw, rh);
                    wgpu.pickBuffer->submitReadback(cmd);   // finishes + submits
                }
                else
                {
                    WGPUCommandBufferDescriptor cbDesc = {};
                    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(cmd, &cbDesc);
                    wgpuQueueSubmit(ctx.queue(), 1, &cb);     // use your queue handle
                    wgpuCommandBufferRelease(cb);
                }
                wgpuCommandEncoderRelease(cmd);
            }

            // Queue writes are ordered with submits, so restoring now is safe here.
            wgpu.render->setTransform(oldTransform);

            wgpu.pendingPick.emplace(std::move(hits), x0, y0, rw, rh, cx, cy);
            wgpu.pickShape = true;
            Fl::add_timeout(0.0, pickShapePoll_cb, this);
            return none;
        }
        // TimelineViewport::PickResult Viewport::_pickShape(
        //     int mx, int my, const math::Matrix4x4f& mvp,
        //     const OTIO_NS::RationalTime& time,
        //     const std::vector<std::shared_ptr<draw::Annotation>>& annotations,
        //     int radius)
        // {
        //     TLRENDER_P();
        //     MRV2_WGPU();

        //     PickResult none;
        //     if (!wgpu.render || !wgpu.lines)
        //         return none;

        //     const auto viewportSize = getViewportSize();

        //     wgpu::OffscreenBufferOptions options;
        //     options.colorType = image::PixelType::RGBA_U8;
        //     options.depth = wgpu::OffscreenDepth::kNone;
        //     options.stencil = wgpu::OffscreenStencil::kNone;
        //     options.clear = true;
        //     options.clearColor = image::Color4f(0.F, 0.F, 0.F, 0.F);
        //     options.pbo = true;
        //     if (wgpu::doCreate(wgpu.pickBuffer, viewportSize, options))
        //         wgpu.pickBuffer = wgpu::OffscreenBuffer::create(ctx,
        //                                                         viewportSize,
        //                                                         options);

        //     // Index -> shape; id = index + 1 (0 is background).
        //     std::vector<PickResult> hits;

        //     // Save state the pass touches.
        //     const auto oldTransform = wgpu.render->getTransform();

        //     {
        //         WGPUCommandEncoderDescriptor encoderDesc = {};
        //         encoderDesc.label = {
        //             "Pick Readback Encoder",
        //             WGPU_STRLEN };

        //         WGPUCommandEncoder cmd =
        //             wgpuDeviceCreateCommandEncoder(ctx.device,
        //                                            &encoderDesc);

        //         // Start the annotation render.
        //         timeline::RenderOptions renderOptions;
        //         renderOptions.vaoSize = 16 * memory::megabyte;
        //         renderOptions.colorBuffer = image::PixelType::RGBA_U8;
        //         renderOptions.glyphTexture = false;

        //         const std::string pipelineGroup = "pick";
        //         wgpu.render->beginPass(cmd,
        //                                wgpu.pickBuffer, viewportSize,
        //                                renderOptions, pipelineGroup);
        //         wgpu.render->setTransform(mvp);
        //         wgpu.render->beginRenderPass();

        //         for (const auto& annotation : annotations)
        //         {
        //             if (!annotation->allFrames &&
        //                 time.floor() != annotation->time.floor())
        //                 continue;   // no ghosts: they shouldn't be selectable

        //             for (const auto& shape : annotation->shapes)
        //             {
        //                 // Destructive / non-geometric shapes can't be picked.
        //                 if (dynamic_cast<WGPUErasePathShape*>(shape.get()) ||
        //                     dynamic_cast<WGPUTextShape*>(shape.get()) ||
        //                     dynamic_cast<WGPULinkShape*>(shape.get()) ||
        //                     // dynamic_cast<WGPUVoiceOverShape*>(shape.get()) ||
        //                     dynamic_cast<draw::NoteShape*>(shape.get()))
        //                     continue;

        //                 hits.push_back({annotation, shape});
        //                 const auto color = idToColor(hits.size());

        //                 wgpu.lines->setPickColor(color);
        //                 wgpu.render->setPickColor(color);
        //                 wgpu.render->setTransform(mvp);

        //                 if (auto wgpuShape = dynamic_cast<WGPUPathShape*>(shape.get()))
        //                 {
        //                     wgpuShape->draw(wgpu.render, wgpu.lines);
        //                 }
        //                 else if (auto wgpuShape = dynamic_cast<WGPUShape*>(shape.get()))
        //                 {
        //                     wgpuShape->draw(wgpu.render, wgpu.lines);
        //                 }

        //                 wgpu.lines->setPickColor(std::nullopt);
        //                 wgpu.render->setPickColor(std::nullopt);
        //             }
        //         }
        //         wgpu.render->endRenderPass();
        //         wgpu.render->endPass();
        //         wgpu.render->setTransform(oldTransform);

        //         // Read a (2r+1)^2 window around the cursor.
        //         const float scale = static_cast<float>(pixel_w()) / w();   // HiDPI
        //         const int cx = static_cast<int>(mx * scale);
        //         const int cy = viewportSize.h - 1 - static_cast<int>(my * scale);
        //         const int x0 = std::max(0, cx - radius);
        //         const int y0 = std::max(0, cy - radius);
        //         const int x1 = std::min(viewportSize.w - 1, cx + radius);
        //         const int y1 = std::min(viewportSize.h - 1, cy + radius);
        //         const int rw = x1 - x0 + 1, rh = y1 - y0 + 1;

        //         wgpu.pickBuffer->readPixels(cmd, x0, y0, rw, rh);
        //         wgpu.pickBuffer->submitReadback(cmd);

        //         wgpuCommandEncoderRelease(cmd);

        //         wgpu.pendingPick.emplace(std::move(hits),
        //                                  x0, y0, rw, rh, cx, cy);
        //         wgpu.pickShape = true;
        //         Fl::add_timeout(0.0, pickShapePoll_cb, this);
        //         return none;
        //     }
        // }

    }
}
