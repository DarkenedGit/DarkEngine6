// Builds one mip of a sampled texture from the level above it. Levels match buildMipChain
// (Render/TextureMips.cpp): TexelRange matches mipTexelRange, and AverageByte matches
// mipAverageByte. RGBA8 views are UNORM and carry bytes, so sRGB is decoded and encoded here
// (a UAV cannot be _SRGB). The default permutation is the RGBA8 byte average.
// MIP_SRGB, MIP_NORMAL and MIP_FLOAT select the other kernels.

cbuffer MipGenConstants : register(b0)
{
    uint srcWidth;
    uint srcHeight;
    uint dstWidth;
    uint dstHeight;
};

Texture2D<float4>   gSrc : register(t0);
RWTexture2D<float4> gDst : register(u0);

void TexelRange(uint dst, uint dstCount, uint srcCount, out uint begin, out uint end)
{
    begin = dst * 2u;
    end   = (dst + 1u == dstCount) ? srcCount : (begin + 2u);
    begin = min(begin, srcCount);
    end   = min(end, srcCount);
}

uint ToByte(float value)
{
    return (uint)clamp(floor(value * 255.0f + 0.5f), 0.0f, 255.0f);
}

uint AverageByte(uint sum, uint count)
{
    return min((2u * sum + count) / (2u * count), 255u);
}

// The CPU stores (uint8_t)(u * 255 + 0.5). k / 255 converts back to k exactly in a UNORM store.
float EncodeByte(float value)
{
    return floor(saturate(value) * 255.0f + 0.5f) / 255.0f;
}

float SrgbToLinear(float c)
{
    c = saturate(c);
    return (c <= 0.04045f) ? (c / 12.92f) : pow((c + 0.055f) / 1.055f, 2.4f);
}

float LinearToSrgb(float c)
{
    c = saturate(c);
    return (c <= 0.0031308f) ? (12.92f * c) : (1.055f * pow(c, 1.0f / 2.4f) - 0.055f);
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= dstWidth || id.y >= dstHeight)
        return;

    uint x0;
    uint x1;
    uint y0;
    uint y1;
    TexelRange(id.x, dstWidth, srcWidth, x0, x1);
    TexelRange(id.y, dstHeight, srcHeight, y0, y1);
    const uint count = (x1 - x0) * (y1 - y0);
    if (count == 0)
    {
        gDst[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

#if defined(MIP_FLOAT)
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    for (uint y = y0; y < y1; ++y)
        for (uint x = x0; x < x1; ++x)
            sum += gSrc.Load(int3(x, y, 0));
    gDst[id.xy] = sum / (float)count;
#elif defined(MIP_SRGB)
    float3 sumRgb = float3(0.0f, 0.0f, 0.0f);
    uint   sumA   = 0u;
    for (uint y = y0; y < y1; ++y)
    {
        for (uint x = x0; x < x1; ++x)
        {
            const float4 t = gSrc.Load(int3(x, y, 0));
            sumRgb += float3(SrgbToLinear(ToByte(t.r) / 255.0f), SrgbToLinear(ToByte(t.g) / 255.0f), SrgbToLinear(ToByte(t.b) / 255.0f));
            sumA += ToByte(t.a);
        }
    }
    const float3 lin = sumRgb / (float)count;
    gDst[id.xy] = float4(EncodeByte(LinearToSrgb(lin.r)), EncodeByte(LinearToSrgb(lin.g)), EncodeByte(LinearToSrgb(lin.b)), AverageByte(sumA, count) / 255.0f);
#elif defined(MIP_NORMAL)
    float3 sumN = float3(0.0f, 0.0f, 0.0f);
    uint   sumA = 0u;
    for (uint y = y0; y < y1; ++y)
    {
        for (uint x = x0; x < x1; ++x)
        {
            const float4 t = gSrc.Load(int3(x, y, 0));
            sumN += float3(ToByte(t.r), ToByte(t.g), ToByte(t.b)) / 255.0f * 2.0f - 1.0f;
            sumA += ToByte(t.a);
        }
    }
    const float3 n    = sumN / (float)count;
    const float  len2 = dot(n, n);
    float3       enc  = float3(128.0f, 128.0f, 255.0f) / 255.0f;
    if (len2 >= 1.0e-4f)
    {
        const float3 u = n / sqrt(len2) * 0.5f + 0.5f;
        enc            = float3(EncodeByte(u.x), EncodeByte(u.y), EncodeByte(u.z));
    }
    gDst[id.xy] = float4(enc, AverageByte(sumA, count) / 255.0f);
#else
    uint4 sum = uint4(0u, 0u, 0u, 0u);
    for (uint y = y0; y < y1; ++y)
    {
        for (uint x = x0; x < x1; ++x)
        {
            const float4 t = gSrc.Load(int3(x, y, 0));
            sum += uint4(ToByte(t.r), ToByte(t.g), ToByte(t.b), ToByte(t.a));
        }
    }
    gDst[id.xy] = float4(AverageByte(sum.r, count), AverageByte(sum.g, count), AverageByte(sum.b, count), AverageByte(sum.a, count)) / 255.0f;
#endif
}
