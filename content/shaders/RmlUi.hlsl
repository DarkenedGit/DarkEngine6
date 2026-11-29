// Player UI. RmlUi positions are window pixels, origin top-left, Y down.
// Vertex color and generated textures are premultiplied sRGB stored in an UNORM target.
// gFlipV stays 0. RmlUi 6.3 font atlases and file textures are both top-left.

cbuffer RmlCb : register(b0)
{
    float4x4 gTransform;
    float    gFlipV;
    float    gOpacity;
    float2   gTexel;
    float2   gUvMin;
    float2   gUvMax;
    float4   gWeights0;
    float4   gWeights1;
};

Texture2D    gTexture : register(t0);
Texture2D    gMask    : register(t1);
SamplerState gSampler : register(s0);

struct VSIn
{
    float2 position : POSITION;
    float4 color    : COLOR;
    float2 uv       : TEXCOORD;
};

struct VSOut
{
    float4 position : SV_Position;
    float4 color    : COLOR;
    float2 uv       : TEXCOORD;
};

VSOut VSMain(VSIn v)
{
    VSOut o;
    o.position = mul(gTransform, float4(v.position, 0.0, 1.0));
    o.color    = v.color;
    o.uv       = v.uv;
    return o;
}

float4 PSMain(VSOut i) : SV_Target
{
    float2 uv = float2(i.uv.x, lerp(i.uv.y, 1.0 - i.uv.y, gFlipV));
    return gTexture.Sample(gSampler, uv) * i.color;
}

VSOut VSFull(uint id : SV_VertexID)
{
    float2 uv = float2(float((id << 1) & 2), float(id & 2));
    VSOut o;
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv       = uv;
    o.color    = float4(1.0, 1.0, 1.0, 1.0);
    return o;
}

float WeightAt(int index)
{
    float4 packed = (index < 4) ? gWeights0 : gWeights1;
    return packed[index & 3];
}

float4 PSCopy(VSOut i) : SV_Target
{
    float2 uv = clamp(i.uv, gUvMin, gUvMax);
    return gTexture.Sample(gSampler, uv) * gOpacity;
}

// mask-image. The mask layer's alpha is coverage. RGB is ignored.
float4 PSMask(VSOut i) : SV_Target
{
    float2 uv = clamp(i.uv, gUvMin, gUvMax);
    return gTexture.Sample(gSampler, uv) * gMask.Sample(gSampler, uv).a;
}

// Brightness, contrast, invert, grayscale, sepia, hue-rotate, saturate.
// This pass reuses gTransform as the color matrix. VSFull does not read b0.
// Alpha is copied. The multiply runs in premultiplied space, so the constant column scales with alpha.
float4 PSColor(VSOut i) : SV_Target
{
    float2 uv = clamp(i.uv, gUvMin, gUvMax);
    float4 texColor = gTexture.Sample(gSampler, uv);
    float3 transformed = mul(gTransform, texColor).rgb;
    return float4(transformed, texColor.a);
}

// drop-shadow. gTexel is the UV offset (sample where the element was). gWeights0 is the premultiplied shadow color.
// Samples outside the scissor contribute nothing, so the edge does not smear.
float4 PSDrop(VSOut i) : SV_Target
{
    float2 uv = i.uv + gTexel;
    float2 inside = step(gUvMin, uv) * step(uv, gUvMax);
    float alpha = gTexture.Sample(gSampler, uv).a * inside.x * inside.y;
    return gWeights0 * alpha;
}

float4 PSBlur(VSOut i) : SV_Target
{
    float2 uv = clamp(i.uv, gUvMin, gUvMax);
    float4 color = gTexture.Sample(gSampler, uv) * WeightAt(0);
    [unroll]
    for (int tap = 1; tap < 8; ++tap)
    {
        float w = WeightAt(tap);
        float2 delta = gTexel * float(tap);
        float2 left = clamp(i.uv - delta, gUvMin, gUvMax);
        float2 right = clamp(i.uv + delta, gUvMin, gUvMax);
        color += gTexture.Sample(gSampler, left) * w;
        color += gTexture.Sample(gSampler, right) * w;
    }
    return color;
}

// CSS gradients. uv is the element's local pixel position, not a texture coordinate.
cbuffer RmlGradient : register(b1)
{
    float4 gMeta;     // func, stop count, p.x, p.y
    float4 gVector;   // v.x, v.y
    float4 gPos0;     // stop positions 0..3
    float4 gPos1;     // stop positions 4..7
    float4 gColor[8];
};

float GradPos(int index)
{
    switch (index)
    {
    case 0: return gPos0.x;
    case 1: return gPos0.y;
    case 2: return gPos0.z;
    case 3: return gPos0.w;
    case 4: return gPos1.x;
    case 5: return gPos1.y;
    case 6: return gPos1.z;
    default: return gPos1.w;
    }
}

float4 GradColor(int index)
{
    switch (index)
    {
    case 0: return gColor[0];
    case 1: return gColor[1];
    case 2: return gColor[2];
    case 3: return gColor[3];
    case 4: return gColor[4];
    case 5: return gColor[5];
    case 6: return gColor[6];
    default: return gColor[7];
    }
}

float4 MixStops(float t)
{
    float4 color = GradColor(0);
    const int count = (int)gMeta.y;
    [unroll]
    for (int i = 1; i < 8; ++i)
    {
        if (i < count)
        {
            const float w = smoothstep(GradPos(i - 1), GradPos(i), t);
            color = lerp(color, GradColor(i), w);
        }
    }
    return color;
}

float4 PSGradient(VSOut i) : SV_Target
{
    const int func = (int)gMeta.x;
    const float2 p = gMeta.zw;
    const float2 v = gVector.xy;
    const float2 delta = i.uv - p;
    float t = 0.0;
    if (func == 0 || func == 3)
    {
        const float span = max(dot(v, v), 1e-6);
        t = dot(v, delta) / span;
    }
    else if (func == 1 || func == 4)
    {
        t = length(v * delta);
    }
    else if (func == 2 || func == 5)
    {
        // GLSL mat2(v.x, -v.y, v.y, v.x) is column-major.
        const float2 turned = float2(v.x * delta.x + v.y * delta.y, -v.y * delta.x + v.x * delta.y);
        t = 0.5 + atan2(-turned.x, turned.y) / (2.0 * 3.14159265);
    }
    if (func >= 3)
    {
        const float t0 = GradPos(0);
        const float t1 = GradPos(max((int)gMeta.y - 1, 0));
        const float span = t1 - t0;
        if (span > 1e-6)
        {
            const float u = (t - t0) / span;
            t = t0 + (u - floor(u)) * span;
        }
    }
    return i.color * MixStops(t);
}
