// The exposure meter's per-texel sample, shared by the pixel reduce (AutoExposure.hlsl) and the
// compute histogram (AutoExposureHistogram.hlsl) so both meter the same image the same way.
#ifndef AUTO_EXPOSURE_METER_HLSLI
#define AUTO_EXPOSURE_METER_HLSLI

#include "Depth.hlsli"

float luma709(float3 c)
{
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

// (log2 luminance, weight) of the HDR texel under `uv` (0..1 over the meter grid; `dim` is the HDR
// size). Sky weighs 0, the centre 1, falling to 0.15 at the corners; luminance is floored at 1e-4.
// A point load, so a sky texel does not bleed into a ground texel and zero its weight.
float2 MeterSample(Texture2D hdrTex, Texture2D depthTex, float2 uv, int2 dim)
{
    int2   srcPx = clamp(int2(uv * float2(dim)), int2(0, 0), dim - int2(1, 1));
    float3 hdr   = hdrTex.Load(int3(srcPx, 0)).rgb;
    float  depth = depthTex.Load(int3(srcPx, 0)).r;
    float  r     = length(uv * 2.0f - float2(1.0f, 1.0f));
    float  w     = IsSkyDepth(depth) ? 0.0f : lerp(0.15f, 1.0f, saturate(1.0f - r));
    return float2(log2(max(luma709(hdr), 1.0e-4f)), w);
}

#endif
