#version 450

// One instance per sampled pixel; four vertices make its dot.
layout(location = 0) in vec4 inColor;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform Push
{
    vec2  offset;       // top-left of the visible part, in scope units
    vec2  viewSize;     // size of the visible part, in FLTK units
    float diameter;
    float chromaNorm;
    float invRefWhite;
    int   method;       // 0 = BT.601, 1 = BT.709, 2 = BT.2020
    int   transfer;     // 0 = none, 1 = HDR10 PQ, 2 = Display P3, 3 = original
} pc;

vec3 pqToLinear(vec3 N)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;
    vec3 Np = pow(max(N, vec3(0.0)), vec3(1.0 / m2));
    return pow(max(Np - c1, vec3(0.0)) / (c2 - c3 * Np), vec3(1.0 / m1));
}

vec3 srgbToLinear(vec3 V)
{
    vec3 lo = V / 12.92;
    vec3 hi = pow(max((V + 0.055) / 1.055, vec3(0.0)), vec3(2.4));
    return mix(hi, lo, vec3(lessThanEqual(V, vec3(0.04045))));
}

vec3 oetf709(vec3 L)
{
    vec3 lo = 4.5 * L;
    vec3 hi = 1.0993 * pow(max(L, vec3(0.0)), vec3(0.45)) - 0.0993;
    return mix(hi, lo, vec3(lessThan(L, vec3(0.018053968510807))));
}

vec3 mulRows(vec3 r0, vec3 r1, vec3 r2, vec3 v)
{
    return max(vec3(dot(r0, v), dot(r1, v), dot(r2, v)), vec3(0.0));
}

vec2 toCbCr(vec3 c)
{
    if (pc.method == 0)
    {
        float y = dot(c, vec3(0.299, 0.587, 0.114));
        return vec2((c.b - y) * 0.5643, (c.r - y) * 0.7132);
    }
    if (pc.method == 1)
    {
        float y = dot(c, vec3(0.2126, 0.7152, 0.0722));
        return vec2((c.b - y) / 1.8556, (c.r - y) / 1.5748);
    }
    float y = dot(c, vec3(0.2627, 0.6780, 0.0593));
    return vec2((c.b - y) / 1.8814, (c.r - y) / 1.4746);
}

void main()
{
    vec3 color = inColor.rgb;
    vec3 chroma = color;
    bool converted = (pc.transfer == 3);

    if (pc.transfer == 1)
    {
        chroma = pqToLinear(chroma);
        if (pc.method == 2)
        {
            chroma *= pc.invRefWhite;
        }
        else
        {
            chroma = mulRows(vec3( 1.66049100, -0.58764114, -0.07284987),
                             vec3(-0.12455047,  1.13288989, -0.00833942),
                             vec3(-0.01815076, -0.10057889,  1.11872966),
                             chroma);
            chroma = oetf709(clamp(chroma * pc.invRefWhite, 0.0, 1.0));
            converted = true;
        }
    }
    else if (pc.transfer == 2)
    {
        chroma = srgbToLinear(chroma);
        if (pc.method == 2)
        {
            chroma = mulRows(vec3( 0.75383303, 0.19859737, 0.04756960),
                             vec3( 0.04574385, 0.94177722, 0.01247893),
                             vec3(-0.00121034, 0.01760243, 0.98360900),
                             chroma);
        }
        else
        {
            chroma = mulRows(vec3( 1.22494018, -0.22494018, 0.0),
                             vec3(-0.04205695,  1.04205695, 0.0),
                             vec3(-0.01963755, -0.07863605, 1.09827360),
                             chroma);
            chroma = oetf709(chroma);
            converted = true;
        }
    }

    vec3 dotColor;
    if (pc.method == 2)
        dotColor = pow(max(chroma, vec3(0.0)), vec3(1.0 / 2.2));
    else if (converted)
        dotColor = chroma;
    else
        dotColor = color;
    outColor = vec4(clamp(dotColor, 0.0, 1.0), 1.0);

    const float kScale = 0.85;
    float R = pc.diameter * 0.5;
    vec2 cbcr = toCbCr(chroma) / pc.chromaNorm;
    vec2 off = trunc(clamp(vec2(cbcr.x, -cbcr.y) * R * kScale,
                           vec2(-pc.diameter), vec2(pc.diameter)));

    float size = max(1.0, floor(pc.diameter / 270.0));
    vec2 corner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
    vec2 pos = floor(vec2(R)) + off - floor(size * 0.5) + corner * size;

    gl_Position = vec4((pos - pc.offset) / pc.viewSize * 2.0 - 1.0, 0.0, 1.0);
    if (any(isnan(chroma)) || any(isinf(chroma)))
        gl_Position = vec4(2.0, 2.0, 0.0, 1.0); // off screen
}
