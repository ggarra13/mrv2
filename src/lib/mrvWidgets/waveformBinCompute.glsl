#version 450

// Bins every sample into the waveform's cells.  Each cell accumulates the
// brightness added to it and the brightest value asked of it.
layout(local_size_x = 128) in;

layout(std430, binding = 0) readonly buffer Samples { vec4 samples[]; };
layout(std430, binding = 1) buffer Bins { uint bins[]; };

layout(push_constant) uniform Push
{
    int   width;
    int   height;
    uint  count;
    int   mode;       // 0 = monochrome, 1 = RGB, 2 = parade
    int   hdr;
    int   logScale;
    float maxValue;
    int   transfer;   // 0 = none, 1 = HDR10 PQ, 2 = Display P3
} pc;

float toLinear(float v)
{
    if (pc.transfer == 1)
    {
        const float m1 = 2610.0 / 16384.0;
        const float m2 = 2523.0 / 4096.0 * 128.0;
        const float c1 = 3424.0 / 4096.0;
        const float c2 = 2413.0 / 4096.0 * 32.0;
        const float c3 = 2392.0 / 4096.0 * 32.0;
        float Np = pow(max(v, 0.0), 1.0 / m2);
        float l = pow(max(Np - c1, 0.0) / (c2 - c3 * Np), 1.0 / m1);
        return l * 10000.0 / 203.0;
    }
    if (pc.transfer == 2)
        return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
    return v;
}

int toRow(float v)
{
    float n;
    if (pc.hdr == 0)
        n = v;
    else if (pc.logScale != 0)
        n = log2(max(v, 0.0) + 1.0) / log2(pc.maxValue + 1.0);
    else
        n = v / pc.maxValue;
    n = clamp(n, 0.0, 1.0);
    return pc.height - 1 - int(n * float(pc.height - 1));
}

void plot(int x, int y, int channel, uint value)
{
    if (x < 0 || x >= pc.width || y < 0 || y >= pc.height || value == 0u)
        return;
    int i = (y * pc.width + x) * 3 + channel;
    atomicAdd(bins[i], (value + 15u) / 16u);
    atomicMax(bins[pc.width * pc.height * 3 + i], value);
}

void plot(int x, int y, uvec3 color)
{
    plot(x, y, 0, color.r);
    plot(x, y, 1, color.g);
    plot(x, y, 2, color.b);
}

void main()
{
    uint index = gl_GlobalInvocationID.x;
    if (index >= pc.count)
        return;

    vec3 c = samples[index].rgb;
    float pct = samples[index].a;   // horizontal position, 0 to 1
    if (any(isnan(c)))
        return;

    if (pc.mode == 1)
    {
        int x = int(pct * float(pc.width));
        for (int i = 0; i < 3; ++i)
            plot(x, toRow(toLinear(c[i])), i, 255u);
        return;
    }

    if (pc.mode == 2)
    {
        int column = pc.width / 3;
        int x = int(pct * float(column));
        const uvec3 colors[3] = uvec3[3](
            uvec3(255, 60, 60), uvec3(60, 255, 60), uvec3(80, 140, 255));
        for (int i = 0; i < 3; ++i)
            plot(i * column + x, toRow(toLinear(c[i])), colors[i]);
        return;
    }

    float luma = toLinear(dot(c, vec3(0.2126, 0.7152, 0.0722)));
    vec3 color = clamp(c, 0.0, 1.0);
    if (pc.hdr != 0)
        color += (1.0 - color) * clamp(luma - 1.0, 0.0, 1.0);
    plot(int(pct * float(pc.width)), toRow(luma), uvec3(color * 255.0));
}
