// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// Copyright (c) 2025-Present Gonzalo Garramuño
// All rights reserved.

#pragma once

#if defined(TLRENDER_LIBPLACEBO)
extern "C"
{
#    include <libplacebo/dummy.h>
#    include <libplacebo/shaders.h>
}
#endif

#include <tlTimelineVk/HDRPeakDetection.h>
#include <tlTimelineVk/RenderOptions.h>
#include <tlTimelineVk/Render.h>

#include <tlVk/Mesh.h>
#include <tlVk/OffscreenBuffer.h>
#include <tlVk/PipelineCreationState.h>
#include <tlVk/Shader.h>
#include <tlVk/Texture.h>
#include <tlVk/TextureAtlas.h>
#include <tlVk/VAOPool.h>

#include <tlCore/StatsSystem.h>

#if defined(TLRENDER_OCIO)
#    include <OpenColorIO/OpenColorIO.h>
#endif // TLRENDER_OCIO

#include <array>
#include <list>
#include <map>
#include <string>

#if defined(TLRENDER_OCIO)
namespace OCIO = OCIO_NAMESPACE;
#endif // TLRENDER_OCIO

namespace tl
{
    namespace timeline_vlk
    {
        // For drawing
        std::string vertexDummy();
        std::string fragmentDummy();

        std::string vertexSTs();
        std::string fragmentSTs();

        std::string vertexUSD();
        std::string fragmentUSD();

        std::string vertexPBR();
        std::string fragmentPBR();


        std::string vertexSource();
        std::string vertex2Source();
        std::string vertex2NoUVsSource();

        std::string meshFragmentSource();
        std::string colorMeshVertexSource();
        std::string colorMeshFragmentSource();
        std::string textFragmentSource();
        std::string textureFragmentSource();
        std::string differenceFragmentSource();
        std::string multiplyFragmentSource();
        std::string addFragmentSource();
        std::string butterflyFragmentSource();
        std::string debandingFragmentSource(const float threshold = 48.F,
                                            const float range = 16.F,
                                            const int iterations = 1,
                                            const float grain = 32.F);

        // For HDR peak detection
        std::string computeHDRPeakDetection();

        // For pixel conversions
        std::string computeRGB_F16_To_RGBA_F16();
        std::string computeRGB_F32_To_RGBA_F32();

        // For annotations
        std::string softFragmentSource();
        std::string hardFragmentSource();

        // For display
        std::string imageFragmentSource();
        std::string displayVertexSource();
        std::string displayFragmentSource(
            const std::string& ocioICSDef, const std::string& ocioICS,
            const std::string& ocioDef, const std::string& ocio,
            const std::string& lutDef, const std::string& lut,
            timeline::LUTOrder, const std::string& toneMapDef,
            const std::string& toneMap,
            const std::string& debandingDef = "",
            const std::string& debanding = "");

        std::vector<std::shared_ptr<vlk::Texture> > getTextures(
            Fl_Vk_Context&, const image::Info&, const timeline::ImageFilters&,
            size_t offset = 0);

        void setActiveTextures(
            const image::Info& info,
            const std::vector<std::shared_ptr<vlk::Texture> >&,
            size_t offset = 0);

#if defined(TLRENDER_OCIO)
        struct OCIOData
        {
            ~OCIOData();

            OCIO::ConstConfigRcPtr config;
            OCIO::DisplayViewTransformRcPtr transform;
            OCIO::LegacyViewingPipelineRcPtr lvp;
            OCIO::ConstProcessorRcPtr processor;
            OCIO::ConstGPUProcessorRcPtr gpuProcessor;
            OCIO::GpuShaderDescRcPtr icsDesc;
            OCIO::GpuShaderDescRcPtr shaderDesc;
            std::vector<std::shared_ptr<vlk::Texture> > textures;
        };

        struct OCIOLUTData
        {
            ~OCIOLUTData();

            OCIO::ConstConfigRcPtr config;
            OCIO::FileTransformRcPtr transform;
            OCIO::ConstProcessorRcPtr processor;
            OCIO::ConstGPUProcessorRcPtr gpuProcessor;
            OCIO::GpuShaderDescRcPtr shaderDesc;
            std::vector<std::shared_ptr<vlk::Texture> > textures;
        };

#endif // TLRENDER_OCIO

#if defined(TLRENDER_LIBPLACEBO)
        struct LibPlaceboData
        {
            LibPlaceboData(Fl_Vk_Context& ctx,
                           const bool peak_detection = false);
            ~LibPlaceboData();

            // Libplacebo variables
            pl_log log;
            pl_gpu gpu;
            pl_shader shader;
            pl_shader_obj state = nullptr;
            const pl_shader_res* res = nullptr;

            std::vector<pl_shader_var> pcUBOvars;
            void* pcUBOData = nullptr;
            size_t pcUBOSize = 0;

            // Peak detection variables
            float maxPeak = 0;
            float avgPeak = 0;


            // Vulkan variables
            Fl_Vk_Context& ctx;
            std::vector<VkFence> ssboFences;
            std::vector<VkCommandBuffer> ssboCmds;
            VkCommandPool ssboCmdPool = VK_NULL_HANDLE;

            std::vector<std::shared_ptr<vlk::Texture> > textures;
        };
#endif

        struct Render::Private
        {
            // Vulkan variables
            VkCommandBuffer cmd;
            std::shared_ptr<vlk::OffscreenBuffer> fbo;
            VkRenderPass renderPass;

            // Current frame in the swapchain
            int32_t frameIndex; // must be an int32_t not an uint32_t.

            monitor::Capabilities monitor;

            math::Size2i renderSize;
            timeline::OCIOOptions ocioOptions;
            timeline::LUTOptions lutOptions;
            timeline::HDROptions hdrOptions;
            timeline::ShaderOptions shaderOptions;
            unsigned bindingIndex = 7;
            timeline::RenderOptions renderOptions;

            // Mapping of last image to textures (YUV planes for example)
            struct ImageSlot
            {
                std::vector<std::shared_ptr<vlk::Texture> > textures;
                std::shared_ptr<image::Image> last;
            };
            std::map<std::string, ImageSlot> imageSlots;
            std::map<const void*, int> imageOrdinal;

            //! Variable to cache source code to avoid recreation of shader
            //! when possible
            std::string oldSource;


#if defined(TLRENDER_OCIO)
            std::unique_ptr<OCIOData> ocioData;
            std::unique_ptr<OCIOLUTData> lutData;
#endif // TLRENDER_OCIO

#if defined(TLRENDER_LIBPLACEBO)
            std::unique_ptr<LibPlaceboData> placeboData;
#endif

            math::Box2i viewport;
            math::Matrix4x4f transform;
            bool clipRectEnabled = false;
            math::Box2i clipRect;
            std::string currentPipeline;

            //! Pipelines are cached by name AND by this group, so a single
            //! renderer can draw to targets with different render passes
            //! (video, annotations, overlay) without recreating pipelines
            //! every time the target changes.  Empty for the main target.
            std::string pipelineGroup;

            //! State of the outer pass, saved by beginPass().
            struct PassState
            {
                VkCommandBuffer cmd = VK_NULL_HANDLE;
                std::shared_ptr<vlk::OffscreenBuffer> fbo;
                VkRenderPass renderPass = VK_NULL_HANDLE;
                math::Size2i renderSize;
                math::Matrix4x4f transform;
                math::Box2i viewport;
                bool clipRectEnabled = false;
                math::Box2i clipRect;
                std::string pipelineGroup;
                std::string currentPipeline;
                timeline::RenderOptions renderOptions;
            };
            std::vector<PassState> passStack;

            struct FrameGarbage
            {
                std::vector<VkPipeline> pipelines;
                std::vector<VkPipelineLayout> pipelineLayouts;
                std::vector<std::shared_ptr<vlk::ShaderBindingSet> > bindingSets;
                std::vector<std::shared_ptr<vlk::Texture> > textures;
                std::vector<std::shared_ptr<vlk::OffscreenBuffer> > buffers;
            };
            std::array<FrameGarbage, vlk::MAX_FRAMES_IN_FLIGHT> garbage;

            // One arena per frame in flight; an arena is only rewritten after
            // that frame's fence has signalled.
            std::array<std::unique_ptr<vlk::StagingArena>, vlk::MAX_FRAMES_IN_FLIGHT> stagingArenas;

            //! Per-shader pool of binding sets, reused across frames.
            //!
            //! Creating a ShaderBindingSet is expensive (MAX_FRAMES_IN_FLIGHT
            //! descriptor pools + sets, a set layout and VMA UBO buffers),
            //! so instead of building a new one for every draw we hand out
            //! sets from this pool.  Set N of a shader is used for the Nth
            //! draw with that shader in a frame; the cursor is rewound in
            //! begin().  Every set owns one VkDescriptorSet per frame in
            //! flight, and a frame only ever touches its own slot, which is
            //! safe to rewrite once that frame's fence has been waited on
            //! (the same guarantee the garbage lists rely on).
            struct BindingSetPool
            {
                //! Keeps the shader alive so the key cannot be recycled.
                std::shared_ptr<vlk::Shader> shader;
                std::vector<std::shared_ptr<vlk::ShaderBindingSet> > sets;
                size_t cursor = 0;
            };
            std::unordered_map<const vlk::Shader*, BindingSetPool> bindingSetPools;

            std::unordered_map<std::string, std::shared_ptr<vlk::Shader> > shaders;  // Vertex / Fragment
            std::unordered_map<std::string, std::shared_ptr<vlk::Shader> > compute;  // Compute
            std::unordered_map<std::string, std::shared_ptr<vlk::OffscreenBuffer> >
                buffers;
            std::unordered_map<std::string, VkPipelineLayout> pipelineLayouts;
            std::unordered_map<
                std::string, std::pair<vlk::PipelineCreationState, VkPipeline>>
                pipelines;
            std::shared_ptr<TextureCache> textureCache;
            std::shared_ptr<vlk::TextureAtlas> glyphTextureAtlas;
            std::map<image::GlyphInfo, vlk::TextureAtlasID> glyphIDs;
            std::unordered_map<std::string, std::shared_ptr<vlk::VBO> > vbos;
            std::shared_ptr<vlk::VAOPool> vaoPool;

            //! Long-lived pipeline cache (loaded from / saved to disk).
            VkPipelineCache pipelineCache = VK_NULL_HANDLE;

            //! Set by the option setters; the display shader is rebuilt once,
            //! at the start of the next frame, instead of once per setter.
            bool displayShaderDirty = false;

            //! Flag for using display shader on SDR.
            bool sdrOutput = false;

            std::chrono::steady_clock::time_point timer;
            struct Stats
            {
                int time = 0;
                size_t rects = 0;
                size_t meshes = 0;
                size_t meshTriangles = 0;
                size_t text = 0;
                size_t textTriangles = 0;
                size_t textures = 0;
                size_t images = 0;
                size_t pipelineChanges = 0;
            };
            Stats currentStats;
            std::chrono::steady_clock::time_point logTimer;
            std::shared_ptr<system::StatsSystem> statsSystem;

            void createTextMesh(Fl_Vk_Context& ctx, const geom::TriangleMesh2&);
        };
    } // namespace timeline_vlk
} // namespace tl
