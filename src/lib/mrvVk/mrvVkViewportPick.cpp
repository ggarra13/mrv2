

#include "mrvVk/mrvVkShape.h"
#include "mrvVk/mrvVkViewport.h"
#include "mrvVk/mrvVkViewportPrivate.h"

#include <tlCore/Color.h>


namespace mrv
{
    namespace vulkan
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
            MRV2_VK();

            PickResult none;
            if (!vk.render || !vk.lines)
                return none;

            const auto viewportSize = getViewportSize();

            vlk::OffscreenBufferOptions options;
            options.colorType = image::PixelType::RGBA_U8;
            options.depth = vlk::OffscreenDepth::kNone;
            options.stencil = vlk::OffscreenStencil::kNone;
            options.clear = true;
            options.clearColor = image::Color4f(0.F, 0.F, 0.F, 0.F);
            options.pbo = true;
            if (vlk::doCreate(vk.pickBuffer, viewportSize, options))
                vk.pickBuffer = vlk::OffscreenBuffer::create(ctx,
                                                             viewportSize,
                                                             options);


            VkCommandBuffer cmd =
                beginSingleTimeCommands(device(), commandPool());

            // Index -> shape; id = index + 1 (0 is background).
            std::vector<PickResult> hits;

            // Save state the pass touches.
            const auto oldTransform = vk.render->getTransform();

            {
                // Start the annotation render.
                timeline::RenderOptions renderOptions;
                renderOptions.vaoSize = 16 * memory::megabyte;
                renderOptions.colorBuffer = image::PixelType::RGBA_U8;
                renderOptions.glyphTexture = false;

                const std::string pipelineGroup = "pick";
                vk.render->beginPass(cmd, vk.pickBuffer, viewportSize,
                                     renderOptions, pipelineGroup);
                vk.render->setTransform(mvp);
                vk.render->beginRenderPass();

                for (const auto& annotation : annotations)
                {
                    if (!annotation->allFrames &&
                        time.floor() != annotation->time.floor())
                        continue;   // no ghosts: they shouldn't be selectable

                    for (const auto& shape : annotation->shapes)
                    {
                        // Destructive / non-geometric shapes can't be picked.
                        if (dynamic_cast<VKErasePathShape*>(shape.get()) ||
                            dynamic_cast<VKTextShape*>(shape.get()) ||
                            dynamic_cast<VKLinkShape*>(shape.get()) ||
                            dynamic_cast<VKVoiceOverShape*>(shape.get()) ||
                            dynamic_cast<draw::NoteShape*>(shape.get()))
                            continue;

                        hits.push_back({annotation, shape});
                        const auto color = idToColor(hits.size());

                        vk.lines->setPickColor(color);
                        vk.render->setPickColor(color);
                        vk.render->setTransform(mvp);

                        if (auto vkshape = dynamic_cast<VKPathShape*>(shape.get()))
                        {
                            vkshape->draw(vk.render, vk.lines);
                        }
                        else if (auto vkshape = dynamic_cast<VKShape*>(shape.get()))
                        {
                            vkshape->draw(vk.render, vk.lines);
                        }

                        vk.lines->setPickColor(std::nullopt);
                        vk.render->setPickColor(std::nullopt);
                    }
                }
                vk.render->endRenderPass();
                vk.render->endPass();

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
                    vk.render->setTransform(oldTransform);
                    vkFreeCommandBuffers(device(), commandPool(), 1, &cmd);
                    return none;
                }

                vk.pickBuffer->readPixels(cmd, x0, y0, rw, rh);

                vkEndCommandBuffer(cmd);

                vk.pickBuffer->submitReadback(cmd);

                wait_queue();


                vkFreeCommandBuffers(device(), commandPool(), 1, &cmd);

                VkResult result = VK_NOT_READY;
                void* data = nullptr;
                while (result == VK_NOT_READY || data == nullptr)
                {
                    result = vk.pickBuffer->getLatestReadPixels(data);
                }

                uint8_t* px = static_cast<uint8_t*>(data);

                // Nearest non-empty pixel wins; ties go to the shape drawn last
                // (on top).
                uint32_t best = 0;
                int bestDist = std::numeric_limits<int>::max();
                for (int y = 0; y < rh; ++y)
                {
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
                }

                vk.render->setTransform(oldTransform);
                vk.pickBuffer.reset();

                return best ? hits[best - 1] : none;
            }
        }
    }
}
