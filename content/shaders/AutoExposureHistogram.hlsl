// Compute exposure meter for the async compute queue: the same per-texel sample as the pixel reduce
// (AutoExposureMeter.hlsli) over the same quarter-res grid, summed exactly instead of through the 2x2
// pyramid, plus a 64-bin weighted histogram of log2 luminance over [-12, +8] EV.
//   CSClear:      zero the histogram (64 x 1 R32_UINT).
//   CSAccumulate: one 8x8 group per grid tile -> (sum log2(L) * w, sum w) per group (RG32F) and the
//                 group's weights added to the histogram (w quantized to 1/1024).
//   CSFinalize:   one group sums the per-group partials into the 1x1 the readback copies; it has the
//                 layout of the pyramid's last level, so the CPU side reads both alike.
// Constants and bins must match AutoExposurePipeline (kHistogram*, histogramBin).
#pragma pack_matrix(row_major)

#include "AutoExposureMeter.hlsli"

#define AE_BINS 64
#define AE_MIN_EV -12.0f
#define AE_EV_RANGE 20.0f
#define AE_WEIGHT_SCALE 1024.0f
#define AE_GROUP 8
#define AE_FINAL_THREADS 256

cbuffer AutoExposureComputeConstants : register(b0)
{
    float invGridWidth;  // 1 / grid width (the quarter-res level 0 extent)
    float invGridHeight;
    float srcWidth;      // HDR size
    float srcHeight;
    uint  gridWidth;
    uint  gridHeight;
    uint  groupsX;       // per-group partials extent
    uint  groupsY;
};

// One define per entry (see shaders.manifest) so no two resources share a register.
#if defined(AE_FINALIZE)
Texture2D<float2>   gPartialsIn : register(t0);
RWTexture2D<float2> gResult     : register(u0);
#else
RWTexture2D<uint>   gHistogram  : register(u0);
#if defined(AE_ACCUMULATE)
Texture2D           gHdr        : register(t0);
Texture2D           gDepth      : register(t1);
RWTexture2D<float2> gPartials   : register(u1);
#endif
#endif

groupshared float2 gsSum[AE_FINAL_THREADS];
groupshared uint   gsBins[AE_BINS];

uint HistogramBin(float ev)
{
    return uint(clamp(floor((ev - AE_MIN_EV) * (AE_BINS / AE_EV_RANGE)), 0.0f, AE_BINS - 1.0f));
}

#if !defined(AE_FINALIZE) && !defined(AE_ACCUMULATE)
[numthreads(AE_BINS, 1, 1)]
void CSClear(uint3 id : SV_DispatchThreadID)
{
    gHistogram[uint2(id.x, 0)] = 0u;
}
#endif

#if defined(AE_ACCUMULATE)
[numthreads(AE_GROUP, AE_GROUP, 1)]
void CSAccumulate(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    gsBins[gi] = 0u; // 64 threads, 64 bins
    GroupMemoryBarrierWithGroupSync();

    float2 contrib = float2(0.0f, 0.0f);
    if (id.x < gridWidth && id.y < gridHeight)
    {
        // The pixel reduce's SV_Position is the texel centre.
        float2 uv  = (float2(id.xy) + 0.5f) * float2(invGridWidth, invGridHeight);
        int2   dim = int2(max(srcWidth, 1.0f), max(srcHeight, 1.0f));
        float2 s   = MeterSample(gHdr, gDepth, uv, dim);
        contrib    = float2(s.x * s.y, s.y);
        if (s.y > 0.0f)
            InterlockedAdd(gsBins[HistogramBin(s.x)], uint(s.y * AE_WEIGHT_SCALE + 0.5f));
    }
    gsSum[gi] = contrib;
    GroupMemoryBarrierWithGroupSync();

    [unroll]
    for (uint stride = (AE_GROUP * AE_GROUP) / 2; stride > 0; stride >>= 1)
    {
        if (gi < stride)
            gsSum[gi] += gsSum[gi + stride];
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
        gPartials[gid.xy] = gsSum[0];
    if (gsBins[gi] != 0u)
        InterlockedAdd(gHistogram[uint2(gi, 0)], gsBins[gi]);
}
#endif

#if defined(AE_FINALIZE)
[numthreads(AE_FINAL_THREADS, 1, 1)]
void CSFinalize(uint gi : SV_GroupIndex)
{
    float2 sum   = float2(0.0f, 0.0f);
    uint   count = groupsX * groupsY;
    for (uint i = gi; i < count; i += AE_FINAL_THREADS)
        sum += gPartialsIn.Load(int3(int(i % groupsX), int(i / groupsX), 0));
    gsSum[gi] = sum;
    GroupMemoryBarrierWithGroupSync();

    [unroll]
    for (uint stride = AE_FINAL_THREADS / 2; stride > 0; stride >>= 1)
    {
        if (gi < stride)
            gsSum[gi] += gsSum[gi + stride];
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0)
        gResult[uint2(0, 0)] = gsSum[0];
}
#endif
