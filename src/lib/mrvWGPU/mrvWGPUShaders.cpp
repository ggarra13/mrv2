// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#include "mrvWGPU/mrvWGPUShaders.h"

#include <tlCore/StringFormat.h>

// Binding layout (tl::wgpu::Shader numbers @group(0) in declaration order;
// a texture takes two bindings):
//
//   texture / annotation / stereo:
//       addPush("pc")             -> 0
//       addTexture("textureSampler") -> 1 (texture), 2 (sampler)
//       createUniform("ubo")      -> 3   (annotation, stereo only)
//   soft / hard:
//       addPush("pc")             -> 0
//
// Every source is its own module with the entry point "main".

namespace mrv
{
    namespace
    {
        const char* const kPushBlock = R"WGSL(
struct PushConstants
{
    mvp   : mat4x4<f32>,
    color : vec4<f32>,
};
@group(0) @binding(0) var<uniform> pc : PushConstants;
)WGSL";

        const char* const kTextureBlock = R"WGSL(
@group(0) @binding(1) var textureSampler   : texture_2d<f32>;
@group(0) @binding(2) var textureSampler_s : sampler;
)WGSL";

        // enum tl::render::Channels
        // Host struct: struct { int32_t channels, pad0, pad1, pad2; }
        const std::string swizzleSource = R"WGSL(
const Channels_Color : i32 = 0;
const Channels_Red   : i32 = 1;
const Channels_Green : i32 = 2;
const Channels_Blue  : i32 = 3;
const Channels_Alpha : i32 = 4;

struct SwizzleUBO
{
    channels : i32,
    pad0     : i32,
    pad1     : i32,
    pad2     : i32,
};
@group(0) @binding(3) var<uniform> ubo : SwizzleUBO;

fn swizzleFunc(cIn : vec4<f32>, channels : i32) -> vec4<f32>
{
    var c = cIn;
    if (Channels_Red == channels)
    {
        c.g = c.r;
        c.b = c.r;
    }
    else if (Channels_Green == channels)
    {
        c.r = c.g;
        c.b = c.g;
    }
    else if (Channels_Blue == channels)
    {
        c.r = c.b;
        c.g = c.b;
    }
    else if (Channels_Alpha == channels)
    {
        c.r = c.a;
        c.g = c.a;
        c.b = c.a;
    }
    return c;
}
)WGSL";

        // enum mrv::StereoOutput
        // Host struct: struct { int32_t stereo, width, height, pad; }
        const std::string stereoSource = R"WGSL(
const Stereo_Anaglyph     : i32 = 0;
const Stereo_Checkerboard : i32 = 1;
const Stereo_Scanlines    : i32 = 2;
const Stereo_Columns      : i32 = 3;
const Stereo_OpenGL       : i32 = 4;

struct StereoUBO
{
    stereo : i32,
    width  : i32,
    height : i32,
    pad    : i32,
};
@group(0) @binding(3) var<uniform> ubo : StereoUBO;

fn stereoFunc(cIn : vec4<f32>, st : vec2<f32>) -> vec4<f32>
{
    var c = cIn;
    var x : i32 = 0;
    if (Stereo_Scanlines == ubo.stereo)
    {
        let f = st.y * f32(ubo.height);
        x = i32(f % 2.0);
    }
    else if (Stereo_Columns == ubo.stereo)
    {
        let f2 = st.x * f32(ubo.width);
        x = i32(f2 % 2.0);
    }
    else if (Stereo_Checkerboard == ubo.stereo)
    {
        let f  = st.y * f32(ubo.height);
        let f2 = st.x * f32(ubo.width);
        if ((floor(f2) + floor(f)) % 2.0 < 1.0)
        {
            x = 1;
        }
    }
    if (x == 1)
    {
        c = vec4<f32>(0.0, 0.0, 0.0, 0.0);
    }
    return c;
}
)WGSL";
    } // namespace

    std::string textureFragmentSource()
    {
        // pc.color.a replaces the old `opacity` uniform.
        return std::string(kPushBlock) + kTextureBlock + R"WGSL(
@fragment
fn main(@location(0) fTexture : vec2<f32>) -> @location(0) vec4<f32>
{
    let c = textureSampleLevel(textureSampler, textureSampler_s,
                               fTexture, 0.0);
    return c * pc.color.a;
}
)WGSL";
    }

    std::string stereoFragmentSource()
    {
        return std::string(kPushBlock) + kTextureBlock + stereoSource +
               R"WGSL(
@fragment
fn main(@location(0) fTexture : vec2<f32>) -> @location(0) vec4<f32>
{
    var c = textureSampleLevel(textureSampler, textureSampler_s,
                               fTexture, 0.0);
    c = stereoFunc(c, fTexture);
    c.a = c.a * pc.color.a;
    return c;
}
)WGSL";
    }

    std::string annotationFragmentSource()
    {
        // No opacity here, as in the GLSL original.
        return std::string(kTextureBlock) + swizzleSource + R"WGSL(
@fragment
fn main(@location(0) fTexture : vec2<f32>) -> @location(0) vec4<f32>
{
    var c = textureSampleLevel(textureSampler, textureSampler_s,
                               fTexture, 0.0);
    return swizzleFunc(c, ubo.channels);
}
)WGSL";
    }

    std::string softFragmentSource()
    {
        return std::string(kPushBlock) + R"WGSL(
@fragment
fn main(@location(0) fTexture : vec2<f32>) -> @location(0) vec4<f32>
{
    let v       = fTexture - vec2<f32>(0.5, 0.5);
    let ratio   = 1.0 - length(v);
    let radius  = 0.75;
    let feather = 0.25;
    let mult    = smoothstep(radius - feather, radius + feather, ratio);
    var c       = pc.color;
    c.a         = c.a * mult;
    return c;
}
)WGSL";
    }

    std::string hardFragmentSource()
    {
        return std::string(kPushBlock) + R"WGSL(
@fragment
fn main(@location(0) fTexture : vec2<f32>) -> @location(0) vec4<f32>
{
    return pc.color;
}
)WGSL";
    }

} // namespace mrv
