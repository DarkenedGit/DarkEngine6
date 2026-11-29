#pragma once

#include "Render/LightingViews.h"
#include "Render/RenderGraphTypes.h"
#include "Render/RenderTargetPool.h"

#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{

    using Microsoft::WRL::ComPtr;

    class GraphTargets;

    // Offscreen 3D color + G-buffer. Owned by Renderer. Does not record command lists.
    // The textures are graph-registered persistent targets (GraphTargets, render-graph plan Phase 5):
    // Renderer::resize recreates them after its one GPU drain and then calls rebuildViews(). No
    // shader-visible heap: the lighting passes build ring tables from lightingViews().
    class SceneBuffers
    {
    public:
        // The deferred lighting pass's descriptor table, in register order: SRVs t0..t9, then the
        // ColorRemap CBV at slot 10 (kLightingCount views). The pass copies these views into a
        // descriptor-ring table each frame (render-graph plan Phase 6 part 4).
        static constexpr UINT kLightingAlbedo        = 0;
        static constexpr UINT kLightingAttrib        = 1;
        static constexpr UINT kLightingDepth         = 2;
        static constexpr UINT kLightingShadow        = 3;
        static constexpr UINT kLightingHeight        = 4;
        static constexpr UINT kLightingAo            = 5;
        static constexpr UINT kLightingIblIrradiance = 6;
        static constexpr UINT kLightingIblPrefilter  = 7;
        static constexpr UINT kLightingIblBrdfLut    = 8;
        static constexpr UINT kLightingSsr           = 9;
        static constexpr UINT kLightingColorRemap    = 10;
        static constexpr UINT kLightingCount         = 11;

        SceneBuffers() = default;
        ~SceneBuffers();

        SceneBuffers(const SceneBuffers&)            = delete;
        SceneBuffers& operator=(const SceneBuffers&) = delete;

        // G-buffer ClearRTV colors. Must match the optimized clear value the target is registered with.
        static constexpr float kAlbedoClear[4]   = { 0.0f, 0.0f, 0.0f, 0.0f };
        static constexpr float kAttribClear[4]   = { 0.5f, 0.5f, 1.0f, 0.0f };
        static constexpr float kVelocityClear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        static constexpr float kPostClear[4]     = { 0.0f, 0.0f, 0.0f, 1.0f };
        static constexpr float kAoClear[4]         = { 1.0f, 0.0f, 0.0f, 0.0f };
        static constexpr float kSurfaceTagClear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

        // Post (TAA / motion blur output, read by Tonemap). The transient heap is known before create()
        // and never appears later, so the choice is made once: without a heap Post is a registered
        // target imported each frame; with one, addPostPasses' first Post writer creates it per frame.
        static constexpr const char* kPostName = "DE.HdrPost";
        static constexpr bool        registersPost(bool transientsReady)
        {
            return !transientsReady;
        }
        // The per-frame Post: the registered target's output size (Floor), format and clear. Its
        // writers (TAA, or motion blur without TAA) cover every texel, so the first use discards.
        static Rg::TextureDesc postDesc()
        {
            Rg::TextureDesc desc;
            desc.sizeMode = Rg::SizeMode::RelativeToOutput;
            desc.scale    = 1.0f;
            desc.rounding = Rg::SizeRounding::Floor;
            desc.format   = static_cast<uint32_t>(DXGI_FORMAT_R16G16B16A16_FLOAT);
            for (int i = 0; i < 4; ++i)
                desc.clear[i] = kPostClear[i];
            return desc;
        }

        // hdrClear is display-referred (same space as Renderer::setClearColor / swapchain). RGB is converted to linear for the HDR target.
        // HDR, G-buffer, velocity and AO (and Post without a transient heap) at the output size of
        // `targets`. The TAA history is a
        // graph history pair (FrameComposer::history), not a scene buffer.
        bool create(GraphTargets& targets, const float hdrClear[4]);
        // After GraphTargets::resizeAfterDrain: the lighting CPU views for the new resources.
        bool rebuildViews();
        void reset();

        bool     valid() const;
        uint32_t width() const;
        uint32_t height() const;
        bool     matches(uint32_t width, uint32_t height) const
        {
            return valid() && this->width() == width && this->height() == height;
        }

        ID3D12Resource*             hdr() const { return resource(kHdr); }
        ID3D12Resource*             albedo() const { return resource(kAlbedo); }
        ID3D12Resource*             attrib() const { return resource(kAttrib); }
        ID3D12Resource*             velocity() const { return resource(kVelocity); }
        ID3D12Resource*             post() const { return resource(kPost); }
        ID3D12Resource*             ao() const { return resource(kAo); }
        ID3D12Resource*             surfaceTag() const { return resource(kSurfaceTag); }
        D3D12_CPU_DESCRIPTOR_HANDLE hdrRtv() const { return rtv(kHdr); }
        D3D12_CPU_DESCRIPTOR_HANDLE albedoRtv() const { return rtv(kAlbedo); }
        D3D12_CPU_DESCRIPTOR_HANDLE attribRtv() const { return rtv(kAttrib); }
        D3D12_CPU_DESCRIPTOR_HANDLE velocityRtv() const { return rtv(kVelocity); }
        D3D12_CPU_DESCRIPTOR_HANDLE postRtv() const { return rtv(kPost); }
        D3D12_CPU_DESCRIPTOR_HANDLE aoRtv() const { return rtv(kAo); }
        D3D12_CPU_DESCRIPTOR_HANDLE surfaceTagRtv() const { return rtv(kSurfaceTag); }
        D3D12_CPU_DESCRIPTOR_HANDLE hdrSrvCpu() const { return srv(kHdr); }
        D3D12_CPU_DESCRIPTOR_HANDLE velocitySrvCpu() const { return srv(kVelocity); }
        D3D12_CPU_DESCRIPTOR_HANDLE postSrvCpu() const { return srv(kPost); }
        // Graph-owned CPU views — legal CopyDescriptors sources. Overlay albedo is raw UNORM (byte dump).
        D3D12_CPU_DESCRIPTOR_HANDLE albedoSrvCpu() const { return srv(kAlbedo); }
        D3D12_CPU_DESCRIPTOR_HANDLE attribSrvCpu() const { return srv(kAttrib); }
        D3D12_CPU_DESCRIPTOR_HANDLE aoSrvCpu() const { return srv(kAo); }
        D3D12_CPU_DESCRIPTOR_HANDLE surfaceTagSrvCpu() const { return srv(kSurfaceTag); }
        LightingViews               lightingViews() const;
        const float*                hdrClear() const { return m_hdrClear; }

        void transitionHdr(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES after) { transition(cmd, kHdr, after); }
        void transitionAlbedo(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES after) { transition(cmd, kAlbedo, after); }
        void transitionAttrib(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES after) { transition(cmd, kAttrib, after); }
        void transitionVelocity(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES after) { transition(cmd, kVelocity, after); }
        void transitionAo(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES after) { transition(cmd, kAo, after); }
        void transitionSurfaceTag(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES after) { transition(cmd, kSurfaceTag, after); }

        // CPU views the lighting passes read (owned by their systems; stored, not copied). The
        // directional shadow map is not one: the passes bind the frame graph's import of it.
        void setLocalShadowSrvs(D3D12_CPU_DESCRIPTOR_HANDLE arraySrv, D3D12_CPU_DESCRIPTOR_HANDLE recordsSrv)
        {
            m_localShadowCpu        = arraySrv;
            m_localShadowRecordsCpu = recordsSrv;
        }
        void setHeightSrv(D3D12_CPU_DESCRIPTOR_HANDLE heightCpu)
        {
            m_heightCpu = heightCpu;
        }
        void setIblSrvs(D3D12_CPU_DESCRIPTOR_HANDLE irradianceCpu, D3D12_CPU_DESCRIPTOR_HANDLE prefilterCpu, D3D12_CPU_DESCRIPTOR_HANDLE brdfLutCpu)
        {
            m_iblIrrCpu  = irradianceCpu;
            m_iblPrefCpu = prefilterCpu;
            m_iblLutCpu  = brdfLutCpu;
        }
        void setLightingAlbedoRaw(bool raw);
        bool lightingAlbedoRaw() const
        {
            return m_lightingAlbedoRaw;
        }

    private:
        enum Slot : uint32_t
        {
            kHdr,
            kAlbedo,
            kAttrib,
            kVelocity,
            kPost,
            kAo,
            kSurfaceTag,
            kSlotCount,
        };

        ID3D12Resource*             resource(Slot slot) const;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv(Slot slot) const;
        D3D12_CPU_DESCRIPTOR_HANDLE srv(Slot slot) const;
        void                        applyLightingAlbedoView();
        void                        transition(ID3D12GraphicsCommandList* cmd, Slot slot, D3D12_RESOURCE_STATES after);

        // Non-shader-visible: the lighting albedo view and the null SRVs that stand in for unset views.
        enum ViewSlot : UINT
        {
            kViewAlbedo,
            kViewNullTex2D,
            kViewNullTex2DArray,
            kViewNullCube,
            kViewNullBuffer,
            kViewCount,
        };
        D3D12_CPU_DESCRIPTOR_HANDLE view(ViewSlot slot) const;

        GraphTargets*                m_targets = nullptr;
        Rg::TargetId                 m_ids[kSlotCount];
        ComPtr<ID3D12DescriptorHeap> m_viewHeap;
        D3D12_CPU_DESCRIPTOR_HANDLE  m_localShadowCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_localShadowRecordsCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_heightCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_iblIrrCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_iblPrefCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_iblLutCpu{};
        bool                         m_lightingAlbedoRaw = false;
        UINT                         m_srvIncr     = 0;
        float                        m_hdrClear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    };

} // namespace Dark
