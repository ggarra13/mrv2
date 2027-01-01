#version 450

layout(location = 0) in vec2 inPos;
layout(location = 1) in vec3 inColor;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform Push
{
    vec2 offset;
    vec2 viewSize;
} pc;

void main()
{
    outColor = vec4(inColor, 1.0);
    gl_Position = vec4((inPos - pc.offset) / pc.viewSize * 2.0 - 1.0, 0.0, 1.0);
}
