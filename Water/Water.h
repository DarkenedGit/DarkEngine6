#pragma once

#include "Math/AABox3f.h"
#include "Math/MathDefines.h"
#include "Math/Vector3f.h"
#include "Render/DebugRenderState.h"
#include "Render/FrameSetup.h"
#include "Render/Mesh.h"
#include "Terrain/TerrainLod.h"
#include "Water/WaterWaves.h"

#include <cstdint>
#include <vector>

namespace Dark
{

    class Renderer;
    class WaterPipeline;
    struct WaterTables;
    class Camera3D;
    class Frustum3f;
    class ShadowSystem;
    struct SsrSettings;

    class IEnvironmentProvider;

    namespace Math
    {

    class Ray3f;
    }

    namespace Terrain
    {
    class HeightMap;
    }

    // Coarse 1025 HF (1024 cells): chunkCells=16 is 64x64 CPU slots. Streamed tiles use 64.
    constexpr int kWaterChunkCellsCoarse = 64;

    struct WaterDesc
    {
        float waterLevel = 0.0f;
        int   chunkCells = 16;
        float lodDistances[Terrain::kMaxLodLevels]{ 40.0f, 80.0f, 160.0f, 320.0f, 640.0f, 1280.0f, 2560.0f, 5120.0f };
        int   lodDistanceCount = 5;
        WaterParams params{};
    };

    struct WaterChunk
    {
        int                ix = 0;
        int                iz = 0;
        bool               wet = false;
        int                lod = 0;
        Terrain::EdgeMask  edges{};
        int                builtLod = -1;
        uint8_t            builtMask = 0xFF;
        MeshData           cpu;
        Mesh               gpu;
        Math::AABox3f      bounds;
    };

    // Chunked water surface at a world water level. Patches exist only where the
    // height map dips below the water (valleys). LOD matches terrain welding.
    class WaterWorld
    {
    public:
        bool create(const Terrain::HeightMap& heightMap, WaterDesc desc);

        void setParams(const WaterParams& params) { m_params = params; }
        const WaterParams& params() const { return m_params; }
        WaterParams&       params()       { return m_params; }

        // The clock accumulates in double and wraps at kWaterTimePeriodSec, so the float sent to shaders and
        // wave queries keeps sub-millisecond steps and never stalls. Waves, flow and foam jump once per period.
        static constexpr float kWaterTimePeriodSec = 4096.0f;
        static double          wrapWaterTime(double t);

        void  tick(float dt);
        float time() const
        {
            const float t = static_cast<float>(m_time);
            return t >= kWaterTimePeriodSec ? 0.0f : t;
        }
        void  setTime(float t) { m_time = wrapWaterTime(t); }

        // renderer: parked GPU meshes are retired through it (null: freed now, no GPU).
        void updateLod(const Math::Vector3f& cameraPos, Renderer* renderer);
        void rebuildDirtyCpuMeshes();
        bool needsRebuild() const;
        bool createGpu(Renderer& renderer);
        bool uploadDirty(Renderer& renderer);
        // Chunk VB/IB plus anything an LOD swap already parked. The caller
        // owns the list across the destroy of this world.
        void retireGpu(GpuMeshRetire& retire);

        // Stream ribbons built with buildStreamRibbon. Sandbox boot and the Editor both keep them here.
        // No count cap; the frame's water draw slots (WaterPipeline::kMaxWaterDrawsPerFrame) bound what draws.
        struct WaterRibbon
        {
            Mesh          mesh;
            float         flowSpeed = 1.6f;
            Math::AABox3f bounds;
            uint64_t      key = 0; // 0 for boot-loaded ribbons; the Editor keys by entity id
        };
        // key 0 appends. A nonzero key replaces that ribbon; its old mesh goes to `retire`.
        bool         addRibbon(Mesh mesh, float flowSpeed, const Math::AABox3f& bounds, uint64_t key = 0, GpuMeshRetire* retire = nullptr);
        WaterRibbon* findRibbon(uint64_t key);
        // Drops keyed ribbons not in `liveKeys` (key 0 ribbons stay).
        void                            retainRibbons(const std::vector<uint64_t>& liveKeys, GpuMeshRetire& retire);
        void                            removeRibbon(uint64_t key, GpuMeshRetire& retire);
        const std::vector<WaterRibbon>& ribbons() const { return m_ribbons; }

        void draw(
            ID3D12GraphicsCommandList* cmd,
            WaterPipeline& pipeline,
            const Camera3D& camera,
            const Frustum3f* frustum = nullptr,
            const IEnvironmentProvider* env = nullptr,
            const DebugRenderState* debug = nullptr,
            D3D12_GPU_VIRTUAL_ADDRESS lightsVa = 0,
            uint32_t lightCount = 0,
            const uint32_t* waterIndex = nullptr,
            uint32_t frameIndex = 0,
            const WaterTables* tables = nullptr,
            const ShadowSystem* shadows = nullptr,
            const SsrSettings* ssrSettings = nullptr,
            uint32_t drawIndex = 0,
            float underAmount = 0.0f,
            bool ceilingPass = false,
            const ColorRemap& waterRemap = {},
            const ColorRemap& fogRemap = {}) const;

        float heightAtWorld(float x, float z) const;
        bool  tryHeightAtWorld(float x, float z, float& outY) const;

        int  chunksX() const { return m_chunksX; }
        int  chunksZ() const { return m_chunksZ; }
        int  chunkCells() const { return m_chunkCells; }
        int  wetChunkCount() const;
        const WaterChunk* chunk(int ix, int iz) const;

        uint32_t lastDrawCalls() const { return m_lastDrawCalls; }
        uint32_t lastTriangles() const { return m_lastTriangles; }

    private:
        bool chunkIsWet(const Terrain::HeightMap& hm, int ix, int iz) const;
        bool buildChunkMesh(WaterChunk& c);
        void syncWaveBounds();

        const Terrain::HeightMap* m_heightMap = nullptr;
        WaterParams m_params;
        int         m_chunkCells = 16;
        int         m_chunksX    = 0;
        int         m_chunksZ    = 0;
        int         m_maxLod     = 0;
        float       m_lodDistances[Terrain::kMaxLodLevels]{};
        int         m_lodDistanceCount = 0;
        double      m_time = 0.0; // always in [0, kWaterTimePeriodSec)

        std::vector<WaterChunk> m_chunks;
        std::vector<int>        m_lods;
        std::vector<WaterRibbon> m_ribbons;
        GpuMeshRetire           m_gpuRetire;
        bool                     m_warnedRibbonSlots = false;

        mutable uint32_t m_lastDrawCalls = 0;
        mutable uint32_t m_lastTriangles = 0;
    };

} // namespace Dark
