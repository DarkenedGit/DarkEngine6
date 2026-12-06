#pragma once

#include "Render/Mesh.h"
#include "Terrain/GrassRangeSet.h"
#include "Terrain/GrassTypes.h"

#include <cstdint>
#include <wrl/client.h>

struct ID3D12Device;
struct ID3D12GraphicsCommandList;

namespace Dark
{
    class Renderer;

    using Microsoft::WRL::ComPtr;

    struct GrassLodSpan
    {
        const Terrain::GrassBlade*   blades = nullptr;
        uint32_t                     count  = 0;       // slot extent; holes between tiles are never drawn
        const Terrain::GrassRangeSet* dirty = nullptr; // slots written since the last successful draw
    };

    class GrassPipeline
    {
    public:
        static constexpr UINT kRootCb         = 0;
        static constexpr UINT kRootBlades     = 1;
        static constexpr UINT kRootWind       = 2;
        static constexpr UINT kRootBase       = 3;
        static constexpr UINT kRootBaseDwords = 4; // b1 is one 16-byte constant register
        static constexpr UINT kRootIndices    = 4;
        // CPU-visible staging per frame slot. Dirty slots past this wait for later frames.
        static constexpr uint64_t kUploadBytesPerFrame = 8ull * 1024ull * 1024ull;

        GrassPipeline();
        ~GrassPipeline();

        GrassPipeline(const GrassPipeline&)            = delete;
        GrassPipeline& operator=(const GrassPipeline&) = delete;
        GrassPipeline(GrassPipeline&&)                 = delete;
        GrassPipeline& operator=(GrassPipeline&&)      = delete;

        bool create(Renderer& renderer);
        void destroy();

        bool isValid() const
        {
            return m_valid;
        }

        void setWriteSurfaceTag(bool on) { m_writeSurfaceTag = on; }

        // Call once per frame, after beginFrame. Takes over lods[].dirty: on true the caller clears its dirty ranges,
        // on false it keeps them. Dirty slots are copied through the staging ring into a GPU-only buffer, at most
        // kUploadBytesPerFrame per frame; a tile whose slots are still waiting is not drawn that frame.
        // Each entry in tiles is one 8 m tile's full blade span. The caller already dropped tiles outside the frustum.
        // tileWind may be null when tileCount is 0.
        bool draw(ID3D12GraphicsCommandList* cmd, Renderer& renderer, const GrassLodSpan lods[4], const Terrain::GrassTileWind* tileWind, uint32_t tileCount,
                  const Terrain::GrassFrameConstants& frame, const Terrain::GrassTileDraw* tiles, uint32_t tileDraws);

    private:
        bool fail(const char* why);

        Renderer* m_renderer = nullptr;
        bool      m_valid    = false;

        ComPtr<ID3D12RootSignature> m_root;
        ComPtr<ID3D12PipelineState> m_pso[4];
        ComPtr<ID3D12PipelineState> m_psoSurfaceTag[4];
        bool                        m_writeSurfaceTag = false;
        Mesh                        m_mesh[3];

        ComPtr<ID3D12Resource>    m_blades; // DEFAULT heap, one copy shared by every frame
        ComPtr<ID3D12Resource>    m_stage;  // UPLOAD heap, kUploadBytesPerFrame per frame slot
        ComPtr<ID3D12Resource>    m_wind;
        ComPtr<ID3D12Resource>    m_cb;
        uint8_t*                  m_stageMap = nullptr;
        uint8_t*                  m_windMap  = nullptr;
        uint8_t*                  m_cbMap    = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS m_bladeGpu    = 0;
        D3D12_GPU_VIRTUAL_ADDRESS m_windGpu     = 0;
        D3D12_GPU_VIRTUAL_ADDRESS m_cbGpu       = 0;
        ComPtr<ID3D12Resource>    m_identity;      // DEFAULT heap
        ComPtr<ID3D12Resource>    m_identityStage; // filled in create, copied by the first draw, then released
        D3D12_GPU_VIRTUAL_ADDRESS m_identityGpu = 0;
        D3D12_RESOURCE_STATES     m_bladeState  = D3D12_RESOURCE_STATE_COMMON;
        Terrain::GrassRangeSet    m_pending[4];

        // Sized from grassRegionBudget() in create. The radii live in lod.json.
        uint64_t m_bladeSlice = 0;
        uint64_t m_windSlice  = 0;
        uint32_t m_lodSlots[4]{};
        uint32_t m_bladeCap  = 0;
        uint32_t m_windSlots = 0;
    };

} // namespace Dark
