#pragma once

#include "Render/GraphTargets.h"
#include "Render/RenderGraph.h"

#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{

class Renderer;

using Microsoft::WRL::ComPtr;

enum class ExposureMode : uint8_t
{
    Manual,
    Auto
};

// Correction on top of Environment::exposure(). Manual applies 0.
struct AutoExposureSettings
{
    ExposureMode mode        = ExposureMode::Auto;
    float        evBias      = 0.0f;
    float        maxEv       = 1.5f; // clamp of the correction, not of the artistic exposure
    float        adaptBright = 6.0f; // 1/s, view got brighter, exposure falls
    float        adaptDark   = 1.0f; // 1/s, view got darker, exposure rises
};

struct AutoExposureResult
{
    float measuredLuma  = 0.0f; // 0 = no sample this frame
    float evCorrection  = 0.0f;
    float finalExposure = 1.0f; // envExposure * exp2(evCorrection), or envExposure in Manual
};

struct AutoExposureState
{
    float ev = 0.0f;
};

// One weighted luminance. weight <= 0 is ignored, matching a sky pixel in the pyramid.
struct LumaSample
{
    float weight = 0.0f;
    float luma   = 0.0f;
};

// 1×1 pair stored by AutoExposure.hlsl. weight <= 1e-6 → 0 so an all-sky frame is a missing sample.
float measuredLumaFromSums(float logSum, float weight);

// Geometric mean of the samples. A zero-weight sample does not move the result.
float logAverageLuma(const LumaSample* samples, int count);

// Host calls this on scene load, when Auto is turned on, and when the view resizes.
inline void resetAutoExposure(AutoExposureState& state)
{
    state.ev = 0.0f;
}

// evTarget = log2(expectedMetered / (measured * envExposure)) + evBias. expectedMetered is the time-of-day
// value (Sky::Environment::expectedMetered), so only deviations from the clock's brightness are corrected and
// the artistic exposure is applied once. Manual applies correction 0 and does not adapt.
// measured <= 0 or expectedMetered <= 0 keeps state.ev and still applies it (0 until the first good sample).
AutoExposureResult adaptExposure(AutoExposureState& state, float measuredLuma, float envExposure, float expectedMetered, float dt, const AutoExposureSettings& settings);

// The compute meter's histogram (AutoExposureHistogram.hlsl): kAeHistogramBins bins of log2 luminance
// over [kAeHistogramMinEv, kAeHistogramMaxEv], each texel adding its meter weight quantized to
// 1 / kAeHistogramWeightScale. Out-of-range luminance lands in the end bins; sky (weight 0) in none.
inline constexpr uint32_t kAeHistogramBins        = 64;
inline constexpr float    kAeHistogramMinEv       = -12.0f;
inline constexpr float    kAeHistogramMaxEv       = 8.0f;
inline constexpr float    kAeHistogramWeightScale = 1024.0f;

// The bin of a log2 luminance, as the shader computes it.
uint32_t aeHistogramBin(float log2Luma);
// The EV at the centre of `bin`.
float aeHistogramBinEv(uint32_t bin);
// The bin-centre EV below which `fraction` (0..1) of the weight lies. False (outEv untouched) when every
// bin is empty.
bool aeHistogramPercentileEv(const uint32_t* bins, float fraction, float& outEv);

// Which meter wrote a readback slot's last completed copy (None: no copy since create or invalidate).
enum class AeMeterSource : uint8_t
{
    None,
    Pixel,
    Compute
};

// What the host shows for a slot: its source, and the histogram's median EV only when that source is
// the compute meter and the histogram holds weight (an all-sky frame has none).
struct AeHistogramReadout
{
    AeMeterSource source    = AeMeterSource::None;
    bool          hasMedian = false;
    float         medianEv  = 0.0f;
};
// `bins` is read only for Compute; it may be null otherwise.
AeHistogramReadout aeHistogramReadout(AeMeterSource source, const uint32_t* bins);

// Which meter records this frame. Compute (clear, accumulate and finalize on the async compute queue,
// one profiler scope each; the readback copy stays on graphics, which the frame fence covers) only when
// the graph compiles with async compute and the compute PSOs exist. Otherwise the pixel reduce and
// pyramid, declared exactly as before async compute.
struct AutoExposureMeterPlan
{
    bool      compute = false;
    Rg::Queue queue   = Rg::Queue::Graphics;
};
constexpr AutoExposureMeterPlan autoExposureMeterPlan(bool asyncCompute, bool computeReady)
{
    if (!asyncCompute || !computeReady)
        return {};
    return { true, Rg::Queue::AsyncCompute };
}

// The compute meter's declared uses, shared by SceneRenderer and tests.
struct AeClearData
{
    Rg::TextureHandle histogram;
};
struct AeAccumulateData
{
    Rg::TextureHandle hdr, depth, histogram, partials;
};
struct AeFinalizeData
{
    Rg::TextureHandle partials, result;
};
struct AeReadbackData
{
    Rg::TextureHandle result, histogram; // histogram: compute meter only
};

// Quarter-res log/weight pyramid plus a double-buffered 1×1 readback.
// Read the frame-index slot before meter(); that slot was written the last time this
// frame index ran, and the per-frame fence has already waited for it.
class AutoExposurePipeline
{
public:
    static constexpr UINT kFrameCount = 2;
    static constexpr UINT kMaxLevels  = 16;

    AutoExposurePipeline() = default;
    ~AutoExposurePipeline();

    AutoExposurePipeline(const AutoExposurePipeline&)            = delete;
    AutoExposurePipeline& operator=(const AutoExposurePipeline&) = delete;

    // Builds the pipelines and the two readback buffers (D3D12MA, released behind the frame fence
    // through `renderer`; null: released at once, GPU idle; tests). The level chain is graph
    // transients, one per metered frame, so nothing else is registered. The readbacks, their written
    // flags and the host's adapted EV are the only state that outlives a frame.
    bool create(GraphTargets& targets, Renderer* renderer);

    // Level k as a graph transient: output-relative at 1 / (4 * 2^k) (graph sizes floor with a 1 pixel
    // minimum), RG32F. `levelName` is a literal.
    static Rg::TextureDesc levelDesc(UINT index);
    static const char*     levelName(UINT index);
    // Levels drawn for an output of w x h: the pyramid ends at the first 1x1 level. 0 when it never
    // reaches 1x1 within kMaxLevels (metering refuses).
    static uint32_t levelCount(uint32_t outputWidth, uint32_t outputHeight);

    // True when metering can run this frame: a valid pipeline and a transient heap. False otherwise;
    // the host then applies no correction, as with an invalid pipeline. `logSkip`: log the reason
    // once (the frame that asked for metering, not the host's per-frame query).
    bool canMeter(const GraphTargets* targets, bool logSkip = false) const;
    // The output size the pyramid is built for. True (and the readback is dropped) when it differs
    // from the last call: a resize makes the stored 1x1 stale. The first call only records.
    bool noteOutputSize(uint32_t width, uint32_t height);

    // Metering as graph passes: reduce (HDR + depth -> level 0), one downsample per level, then the
    // copy of the last level into this frame's readback slot. No step records a barrier; the passes
    // declare the levels, whose RTVs and extents come from the graph (PassContext).
    // hdrDepth: ring table of the scene HDR and depth SRVs; srcW x srcH is the HDR size.
    void drawReduce(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE hdrDepth, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW, uint32_t srcH) const;
    // Previous level (ring table `src`, srcW x srcH) -> `rtv` (dstW x dstH).
    void drawDownsample(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE src, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW, uint32_t srcH) const;
    // `last` (the 1x1 level or the compute result, in COPY_SOURCE) -> readback slot frameIndex % kFrameCount.
    // `histogram` (compute meter, COPY_SOURCE) goes to the same slot at kHistogramOffset; without it the
    // slot reports no histogram.
    void copyToReadback(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex, ID3D12Resource* last, ID3D12Resource* histogram = nullptr);
    // 0 when this slot has not completed a copy, or the weight was 0.
    float readMeasuredLuma(uint32_t frameIndex) const;
    // The slot's histogram; false when its last copy came from the pixel meter (or none completed).
    bool readHistogram(uint32_t frameIndex, uint32_t (&bins)[kAeHistogramBins]) const;
    // The meter whose copy the slot holds (None until a copy completes).
    AeMeterSource readbackSource(uint32_t frameIndex) const;

    // ---- Compute meter (AutoExposureMeterPlan::compute). The grid is level 0's (quarter-res, floored,
    // at least 1); each 8x8 group writes one (sum y*w, sum w) partial, and finalize sums them exactly into
    // a 1x1 with level 0's format, so the readback and measuredLumaFromSums read it as the pyramid's.
    // The pyramid averages 2x2 blocks of each level, so the two agree to float rounding whenever every
    // level halves evenly (each pyramid texel then averages equal counts); on odd sizes the pyramid's
    // floor drops edge texels and the compute sum does not.
    static uint32_t         gridSize(uint32_t outputTexels);
    static uint32_t         groupCount(uint32_t texels);                               // 8x8 accumulate groups covering `texels`
    static Rg::TextureDesc  histogramDesc();                                           // 64 x 1 R32_UINT
    static Rg::TextureDesc  partialsDesc(uint32_t outputWidth, uint32_t outputHeight); // groups, RG32F
    static Rg::TextureDesc  resultDesc();                                              // 1 x 1 RG32F
    static const char*      histogramName();                                           // the transients' names are literals
    static const char*      partialsName();
    static const char*      resultName();
    static AeClearData      declareClear(Rg::PassBuilder& pb, const AutoExposureMeterPlan& plan);
    static AeAccumulateData declareAccumulate(Rg::PassBuilder& pb, const AutoExposureMeterPlan& plan, Rg::TextureHandle hdr, Rg::TextureHandle depth, Rg::TextureHandle histogram, uint32_t outputWidth,
                                              uint32_t outputHeight);
    static AeFinalizeData   declareFinalize(Rg::PassBuilder& pb, const AutoExposureMeterPlan& plan, Rg::TextureHandle partials);
    // uavs: { histogram }.
    void dispatchClear(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE uavs) const;
    // srvs: { hdr, depth }; uavs: { histogram, partials }. outputW x outputH is the HDR size.
    void dispatchAccumulate(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE srvs, D3D12_GPU_DESCRIPTOR_HANDLE uavs, uint32_t outputW, uint32_t outputH) const;
    // srvs: { partials }; uavs: { result }.
    void dispatchFinalize(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE srvs, D3D12_GPU_DESCRIPTOR_HANDLE uavs, uint32_t outputW, uint32_t outputH) const;
    // The compute PSOs exist and RG32F takes typed UAV stores; false keeps the pixel meter.
    bool computeValid() const;
    // Next reads return 0 until a later meter() completes. Does not change GPU memory.
    void invalidateReadback();
    bool isValid() const;
    void release();

private:
    static constexpr UINT kRootConstants = 0;
    static constexpr UINT kRootSrv       = 1;
    static constexpr UINT kConstantCount = 4;
    // Compute root signature: 8 constants (b0), an SRV table (t0..t1), a UAV table (u0..u1).
    static constexpr UINT kCsRootConstants = 0;
    static constexpr UINT kCsRootSrv       = 1;
    static constexpr UINT kCsRootUav       = 2;
    static constexpr UINT kCsConstantCount = 8;
    // Readback slot layout: the RG32F pair at 0, the histogram row at the next placement alignment.
    static constexpr UINT kHistogramOffset = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    static constexpr UINT kHistogramPitch  = kAeHistogramBins * sizeof(uint32_t);
    static constexpr UINT kReadbackSize    = kHistogramOffset + kHistogramPitch;
    static_assert(kHistogramPitch % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT == 0, "the histogram row is one pitch-aligned row");

    bool createPsos(ID3D12Device* device);
    bool createReadbacks(GraphTargets& targets);
    bool createComputePsos(ID3D12Device* device); // false leaves the pixel meter (logged once)
    void dispatch(ID3D12GraphicsCommandList* cmd, ID3D12PipelineState* pso, D3D12_GPU_DESCRIPTOR_HANDLE srvs, D3D12_GPU_DESCRIPTOR_HANDLE uavs, uint32_t groupsX, uint32_t groupsY, uint32_t outputW,
                  uint32_t outputH) const;
    void resetReadbacks();
    void drawLevel(ID3D12GraphicsCommandList* cmd, ID3D12RootSignature* root, ID3D12PipelineState* pso, D3D12_GPU_DESCRIPTOR_HANDLE table,
                   D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t dstW, uint32_t dstH, uint32_t srcW, uint32_t srcH) const;

    Renderer*                    m_renderer = nullptr; // deferRelease for the readbacks
    ComPtr<ID3D12RootSignature>  m_rootReduce;
    ComPtr<ID3D12RootSignature>  m_rootDownsample;
    ComPtr<ID3D12PipelineState>  m_psoReduce;
    ComPtr<ID3D12PipelineState>  m_psoDownsample;
    ComPtr<ID3D12RootSignature>  m_rootCompute;
    ComPtr<ID3D12PipelineState>  m_csClear;
    ComPtr<ID3D12PipelineState>  m_csAccumulate;
    ComPtr<ID3D12PipelineState>  m_csFinalize;
    GpuResource                  m_readback[kFrameCount]{};
    void*                        m_readbackMapped[kFrameCount]{};
    bool                         m_slotWritten[kFrameCount]{};
    bool                         m_slotHistogram[kFrameCount]{};
    uint32_t                     m_outputWidth  = 0;
    uint32_t                     m_outputHeight = 0;
    mutable bool                 m_loggedSkip   = false;
    bool                         m_loggedCompute = false;
};

} // namespace Dark
