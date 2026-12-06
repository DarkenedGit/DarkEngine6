#include "Water/Water.h"
#include "Water/WaterPipeline.h"
#include "Render/Camera3D.h"
#include "Render/Frustum3f.h"
#include "Render/Renderer.h"
#include "Render/Fog.h"
#include "Render/ShadowSystem.h"
#include "Terrain/HeightMap.h"
#include "Core/Log.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Math/Vector2f.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace Dark
{

using namespace Math;
using namespace Terrain;

    void CopyMatrix(float dst[16], const Matrix4f& m)
    {
        m.store(dst);
    }

    bool WaterWorld::create(const HeightMap& heightMap, WaterDesc desc)
    {
        // LOD swaps already park the old VB/IB. clear() would Release them
        // while a recorded draw can still be unsubmitted or in flight.
        for (WaterChunk& c : m_chunks)
            m_gpuRetire.push(std::move(c.gpu));
        for (WaterRibbon& ribbon : m_ribbons)
            m_gpuRetire.push(std::move(ribbon.mesh));
        m_chunks.clear();
        m_ribbons.clear();
        m_lods.clear();
        m_chunksX    = 0;
        m_chunksZ    = 0;
        m_heightMap  = nullptr;
        m_time       = 0.0;

        if (!heightMap.valid())
        {
            DE_LOG_ERROR("WaterWorld: invalid height map");
            return false;
        }
        if (!isPowerOfTwo(desc.chunkCells))
        {
            DE_LOG_ERROR("WaterWorld: chunkCells must be a power of two");
            return false;
        }

        // Coarse 1025 source: 16-cell chunks would be 64x64 slots. Honor 64 (same as streamed tiles).
        if ((heightMap.width() == kMaxHeightMapSize || heightMap.height() == kMaxHeightMapSize)
            && desc.chunkCells < kWaterChunkCellsCoarse)
        {
            desc.chunkCells = kWaterChunkCellsCoarse;
        }

        const int cellsX = static_cast<int>(heightMap.width()) - 1;
        const int cellsZ = static_cast<int>(heightMap.height()) - 1;
        if (cellsX < desc.chunkCells || cellsZ < desc.chunkCells)
        {
            DE_LOG_ERROR("WaterWorld: height map smaller than one chunk");
            return false;
        }

        m_heightMap        = &heightMap;
        m_chunkCells       = desc.chunkCells;
        m_maxLod           = maxLodForChunkCells(m_chunkCells);
        m_lodDistanceCount = desc.lodDistanceCount;
        if (m_lodDistanceCount < 1)
            m_lodDistanceCount = 1;
        if (m_lodDistanceCount > kMaxLodLevels)
            m_lodDistanceCount = kMaxLodLevels;
        std::memcpy(m_lodDistances, desc.lodDistances, sizeof(float) * kMaxLodLevels);

        m_params = desc.params;
        m_params.waterLevel = desc.waterLevel;

        m_chunksX = cellsX / m_chunkCells;
        m_chunksZ = cellsZ / m_chunkCells;
        m_chunks.resize(static_cast<size_t>(m_chunksX) * m_chunksZ);
        m_lods.assign(m_chunks.size(), 0);

        const float amp = maxWaveAmplitude(m_params);
        int wet = 0;
        for (int z = 0; z < m_chunksZ; ++z)
        {
            for (int x = 0; x < m_chunksX; ++x)
            {
                WaterChunk& c = m_chunks[static_cast<size_t>(z * m_chunksX + x)];
                c.ix        = x;
                c.iz        = z;
                c.wet       = chunkIsWet(heightMap, x, z);
                c.lod       = 0;
                c.edges     = {};
                c.builtLod  = -1;
                c.builtMask = 0xFF;

                const int ox = x * m_chunkCells;
                const int oz = z * m_chunkCells;
                const float x0 = heightMap.worldX(ox);
                const float z0 = heightMap.worldZ(oz);
                const float x1 = heightMap.worldX(ox + m_chunkCells);
                const float z1 = heightMap.worldZ(oz + m_chunkCells);
                const float y0 = m_params.waterLevel - amp;
                const float y1 = m_params.waterLevel + amp;
                c.bounds       = AABox3f(Vector3f(x0, y0, z0), Vector3f(x1, y1, z1));
                if (c.wet)
                    ++wet;
            }
        }

        DE_LOG_INFO(
            "WaterWorld: {}x{} chunks of {}, {} wet, waterLevel {:.2f}",
            m_chunksX,
            m_chunksZ,
            m_chunkCells,
            wet,
            m_params.waterLevel);
        return true;
    }

    bool WaterWorld::chunkIsWet(const HeightMap& hm, int ix, int iz) const
    {
        const int x0 = ix * m_chunkCells;
        const int z0 = iz * m_chunkCells;
        const int x1 = x0 + m_chunkCells;
        const int z1 = z0 + m_chunkCells;
        const float margin = maxWaveAmplitude(m_params);
        const float limit  = m_params.waterLevel + margin;

        // Step by 2 samples — enough to catch valleys without scanning every post.
        for (int z = z0; z <= z1; z += 2)
        {
            for (int x = x0; x <= x1; x += 2)
            {
                if (hm.heightAtWorld(hm.worldX(x), hm.worldZ(z)) < limit)
                    return true;
            }
        }
        // Always test the far corner (loop may skip it when chunkCells is odd-stepped).
        return hm.heightAtWorld(hm.worldX(x1), hm.worldZ(z1)) < limit;
    }

    const WaterChunk* WaterWorld::chunk(int ix, int iz) const
    {
        if (ix < 0 || iz < 0 || ix >= m_chunksX || iz >= m_chunksZ)
            return nullptr;
        return &m_chunks[static_cast<size_t>(iz * m_chunksX + ix)];
    }

    int WaterWorld::wetChunkCount() const
    {
        int n = 0;
        for (const WaterChunk& c : m_chunks)
        {
            if (c.wet)
                ++n;
        }
        return n;
    }

    double WaterWorld::wrapWaterTime(double t)
    {
        constexpr double period = kWaterTimePeriodSec;
        if (!std::isfinite(t))
            return 0.0;
        if (t >= 0.0 && t < period)
            return t;
        double wrapped = std::fmod(t, period);
        if (wrapped < 0.0)
            wrapped += period;
        // fmod of a value just below zero can round up to the period itself.
        return wrapped < period ? wrapped : 0.0;
    }

    void WaterWorld::tick(float dt)
    {
        if (!std::isfinite(dt))
            return;
        m_time = wrapWaterTime(m_time + static_cast<double>(dt));
    }

    void WaterWorld::syncWaveBounds()
    {
        const float amp = maxWaveAmplitude(m_params);
        const float y0  = m_params.waterLevel - amp;
        const float y1  = m_params.waterLevel + amp;
        for (WaterChunk& c : m_chunks)
        {
            c.bounds.Min.y = y0;
            c.bounds.Max.y = y1;
        }
    }

    void WaterWorld::updateLod(const Vector3f& cameraPos, Renderer* renderer)
    {
        if (m_chunks.empty())
            return;
        syncWaveBounds();
        m_gpuRetire.tick(renderer);

        for (WaterChunk& c : m_chunks)
        {
            if (!c.wet)
            {
                c.lod = m_maxLod;
                m_lods[static_cast<size_t>(c.iz * m_chunksX + c.ix)] = c.lod;
                continue;
            }
            const Vector3f center = c.bounds.Center();
            const float dx = center.x - cameraPos.x;
            const float dy = center.y - cameraPos.y;
            const float dz = center.z - cameraPos.z;
            const float dist = sqrtf(dx * dx + dy * dy + dz * dz);
            const int current = (c.builtLod < 0) ? -1 : c.lod;
            c.lod = lodFromDistance(dist, m_lodDistances, m_lodDistanceCount, m_maxLod, current);
            m_lods[static_cast<size_t>(c.iz * m_chunksX + c.ix)] = c.lod;
        }

        restrictNeighborLods(m_lods.data(), m_chunksX, m_chunksZ);

        for (WaterChunk& c : m_chunks)
        {
            c.lod   = m_lods[static_cast<size_t>(c.iz * m_chunksX + c.ix)];
            c.edges = neighborCoarserMask(m_lods.data(), m_chunksX, m_chunksZ, c.ix, c.iz);
            // A dry neighbor is not a mesh, so don't stitch to it.
            auto clearIfDry = [&](int nx, int nz, uint8_t bit)
            {
                if (nx < 0 || nz < 0 || nx >= m_chunksX || nz >= m_chunksZ)
                    return;
                if (!m_chunks[static_cast<size_t>(nz * m_chunksX + nx)].wet)
                    c.edges.bits = static_cast<uint8_t>(c.edges.bits & ~bit);
            };
            clearIfDry(c.ix, c.iz + 1, 1u);
            clearIfDry(c.ix + 1, c.iz, 2u);
            clearIfDry(c.ix, c.iz - 1, 4u);
            clearIfDry(c.ix - 1, c.iz, 8u);
        }
    }

    bool WaterWorld::needsRebuild() const
    {
        for (const WaterChunk& c : m_chunks)
        {
            if (!c.wet)
                continue;
            if (c.builtLod != c.lod || c.builtMask != c.edges.bits || c.cpu.indices.empty())
                return true;
        }
        return false;
    }

    bool WaterWorld::buildChunkMesh(WaterChunk& c)
    {
        if (!m_heightMap)
            return false;

        const int maxLod = m_maxLod;
        const int lod    = Clamp(c.lod, 0, maxLod);
        const int step   = lodStep(lod);
        const int cells  = m_chunkCells / step;
        const int verts  = cells + 1;
        const HeightMap& hm = *m_heightMap;

        MeshData mesh;
        mesh.positions.reserve(static_cast<size_t>(verts) * verts);
        mesh.normals.reserve(static_cast<size_t>(verts) * verts);
        mesh.uvs.reserve(static_cast<size_t>(verts) * verts);

        const int ox = c.ix * m_chunkCells;
        const int oz = c.iz * m_chunkCells;
        const float waterY = m_params.waterLevel;

        for (int z = 0; z < verts; ++z)
        {
            for (int x = 0; x < verts; ++x)
            {
                const int sx = ox + x * step;
                const int sz = oz + z * step;
                const float wx = hm.worldX(sx);
                const float wz = hm.worldZ(sz);
                const float terrainY = hm.heightAtWorld(wx, wz);

                mesh.positions.push_back(Vector3f(wx, waterY, wz));
                mesh.normals.push_back(Vector3f(0.0f, 1.0f, 0.0f));
                // uv.x is 1 so the sheet does not rectangle-fade. uv.y is the bed.
                mesh.uvs.push_back(Vector2f(1.0f, terrainY));
            }
        }
        // Explicit zero. computeTangents would leave w = 1 and the sheet would shade as a stream.
        mesh.tangents.assign(mesh.positions.size(), Vector4f(0.0f, 0.0f, 0.0f, 0.0f));

        if (!buildGridIndices(cells, c.edges, mesh))
            return false;

        c.cpu       = std::move(mesh);
        c.builtLod  = c.lod;
        c.builtMask = c.edges.bits;
        m_gpuRetire.push(std::move(c.gpu));
        return true;
    }

    void WaterWorld::rebuildDirtyCpuMeshes()
    {
        for (WaterChunk& c : m_chunks)
        {
            if (!c.wet)
                continue;
            if (c.builtLod == c.lod && c.builtMask == c.edges.bits && !c.cpu.indices.empty())
                continue;
            if (!buildChunkMesh(c))
                DE_LOG_ERROR("WaterWorld: failed to build chunk ({},{})", c.ix, c.iz);
        }
    }

    bool WaterWorld::createGpu(Renderer& renderer)
    {
        rebuildDirtyCpuMeshes();
        return uploadDirty(renderer);
    }

    bool WaterWorld::uploadDirty(Renderer& renderer)
    {
        bool ok = true;
        for (WaterChunk& c : m_chunks)
        {
            if (!c.wet || c.gpu.valid() || c.cpu.indices.empty())
                continue;
            if (!Mesh::tryCreate(renderer, c.cpu, c.gpu))
            {
                DE_LOG_ERROR("WaterWorld: GPU upload failed for chunk ({},{})", c.ix, c.iz);
                ok = false;
            }
        }
        return ok;
    }

    void WaterWorld::retireGpu(GpuMeshRetire& retire)
    {
        for (WaterChunk& c : m_chunks)
            retire.push(std::move(c.gpu));
        for (WaterRibbon& ribbon : m_ribbons)
            retire.push(std::move(ribbon.mesh));
        m_ribbons.clear();
        retire.takeFrom(m_gpuRetire);
    }

    bool WaterWorld::addRibbon(Mesh mesh, float flowSpeed, const Math::AABox3f& bounds, uint64_t key, GpuMeshRetire* retire)
    {
        if (!mesh.valid())
            return false;
        if (WaterRibbon* existing = key != 0 ? findRibbon(key) : nullptr)
        {
            (retire ? *retire : m_gpuRetire).push(std::move(existing->mesh));
            existing->mesh      = std::move(mesh);
            existing->flowSpeed = flowSpeed;
            existing->bounds    = bounds;
            return true;
        }
        WaterRibbon ribbon;
        ribbon.mesh      = std::move(mesh);
        ribbon.flowSpeed = flowSpeed;
        ribbon.bounds    = bounds;
        ribbon.key       = key;
        m_ribbons.push_back(std::move(ribbon));
        // One draw slot goes to the lake sheet. Past this, the nearest visible ribbons in draw order win.
        if (m_ribbons.size() + 1 > WaterPipeline::kMaxWaterDrawsPerFrame && !m_warnedRibbonSlots)
        {
            m_warnedRibbonSlots = true;
            DE_LOG_WARN(LogCategory::Render, "WaterWorld: {} stream ribbons; only {} water draws fit in a frame, so some may not draw when all are in view", m_ribbons.size(),
                        WaterPipeline::kMaxWaterDrawsPerFrame);
        }
        return true;
    }

    WaterWorld::WaterRibbon* WaterWorld::findRibbon(uint64_t key)
    {
        if (key == 0)
            return nullptr;
        for (WaterRibbon& ribbon : m_ribbons)
        {
            if (ribbon.key == key)
                return &ribbon;
        }
        return nullptr;
    }

    void WaterWorld::retainRibbons(const std::vector<uint64_t>& liveKeys, GpuMeshRetire& retire)
    {
        for (size_t i = 0; i < m_ribbons.size();)
        {
            const uint64_t key  = m_ribbons[i].key;
            bool           keep = key == 0;
            for (size_t k = 0; !keep && k < liveKeys.size(); ++k)
                keep = liveKeys[k] == key;
            if (keep)
            {
                ++i;
                continue;
            }
            retire.push(std::move(m_ribbons[i].mesh));
            m_ribbons.erase(m_ribbons.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }

    void WaterWorld::removeRibbon(uint64_t key, GpuMeshRetire& retire)
    {
        for (size_t i = 0; key != 0 && i < m_ribbons.size(); ++i)
        {
            if (m_ribbons[i].key != key)
                continue;
            retire.push(std::move(m_ribbons[i].mesh));
            m_ribbons.erase(m_ribbons.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
    }

    void WaterWorld::draw(
        ID3D12GraphicsCommandList* cmd,
        WaterPipeline& pipeline,
        const Camera3D& camera,
        const Frustum3f* frustum,
        const IEnvironmentProvider* env,
        const DebugRenderState* debug,
        D3D12_GPU_VIRTUAL_ADDRESS lightsVa,
        uint32_t lightCount,
        const uint32_t* waterIndex,
        uint32_t frameIndex,
        const WaterTables* tables,
        const ShadowSystem* shadows,
        const SsrSettings* ssrSettings,
        uint32_t drawIndex,
        float underAmount,
        bool ceilingPass,
        const ColorRemap& waterRemap,
        const ColorRemap& fogRemap) const
    {
        m_lastDrawCalls = 0;
        m_lastTriangles = 0;
        if (!cmd || !pipeline.isValid())
            return;
        if (drawIndex >= WaterPipeline::kMaxWaterDrawsPerFrame)
            return;

        const DebugFill fill = debug ? debug->fill : DebugFill::Solid;
        const bool lighting  = !debug || debug->lightingActive();
        if (ceilingPass && !(underAmount > 1.0e-4f))
            return;
        pipeline.bind(cmd, fill, false, ceilingPass);

        const Matrix4f viewProj = camera.GetViewProj();
        WaterFrameConstants cb{};
        CopyMatrix(cb.worldViewProj, viewProj);

        const Vector3f cam = camera.GetPosition();
        const float    camPos[3] = { cam.x, cam.y, cam.z };
        const float    light[3]  = { 0.35f, 0.85f, -0.35f };
        WaterPipeline::fillConstants(cb, cb.worldViewProj, camPos, time(), light, m_params, env, lighting);
        if (lighting && lightsVa && waterIndex && lightCount > 0)
        {
            cb.lightCount = lightCount > kWaterLocalLightMax ? kWaterLocalLightMax : lightCount;
            for (uint32_t i = 0; i < cb.lightCount; ++i)
                cb.waterIndex[i] = waterIndex[i];
        }
        FogGpu fogMap{};
        fillFogHeightMap(fogMap, m_heightMap);
        cb.heightOriginX    = fogMap.heightOriginX;
        cb.heightOriginZ    = fogMap.heightOriginZ;
        cb.heightCellSize   = fogMap.heightCellSize;
        cb.heightWorldSizeX = fogMap.heightWorldSizeX;
        cb.heightWorldSizeZ = fogMap.heightWorldSizeZ;
        const bool hasSsr = WaterPipeline::ssrReady(tables);
        WaterPipeline::fillSsr(cb, camera, ssrSettings, !debug || debug->ssrEnabled, hasSsr, env);
        float under = underAmount;
        if (!(under > 0.0f))
            under = 0.0f;
        else if (under > 1.0f)
            under = 1.0f;
        cb.underAmount = under;
        cb.waterRemap  = packColorRemap(waterRemap);
        cb.fogRemap    = packColorRemap(fogRemap);
        const float air = 1.0f - under;
        cb.fogDensity *= air;
        cb.heightFogDensity *= air;
        cb.volumetricFogDensity *= air;

        auto bindFrame = [&]() {
            pipeline.setConstants(cmd, cb, frameIndex, drawIndex);
            pipeline.setLights(cmd, lightsVa);
            pipeline.bindTables(cmd, tables);
            if (shadows && shadows->isValid())
                shadows->bindReceiverCbv(cmd, WaterPipeline::kRootShadowCbv);
        };
        auto drawWet = [&]() {
            const bool pointList = fill == DebugFill::Points;
            for (const WaterChunk& c : m_chunks)
            {
                if (!c.wet || !c.gpu.valid())
                    continue;
                if (frustum && !frustum->Intersects(c.bounds))
                    continue;
                c.gpu.draw(cmd, pointList);
                ++m_lastDrawCalls;
                m_lastTriangles += c.gpu.indexCount() / 3u;
            }
        };

        bindFrame();
        drawWet();
    }

    float WaterWorld::heightAtWorld(float x, float z) const
    {
        const float y = waveHeight(m_params, x, z, time());
        if (!m_heightMap || !m_heightMap->containsXZ(x, z))
            return y;
        const float land  = m_heightMap->heightAtWorld(x, z);
        const float shoal = lakeShoalScale(m_params.waterLevel - land);
        return m_params.waterLevel + (y - m_params.waterLevel) * shoal;
    }

    bool WaterWorld::tryHeightAtWorld(float x, float z, float& outY) const
    {
        // Chop-free on purpose. The swell is scaled by still-water depth so a
        // query near the bank matches the mesh. Walkability does not use the bank chop.
        if (!m_heightMap || !m_heightMap->containsXZ(x, z))
            return false;
        const float land  = m_heightMap->heightAtWorld(x, z);
        const float full  = waveHeight(m_params, x, z, time());
        const float shoal = lakeShoalScale(m_params.waterLevel - land);
        const float y     = m_params.waterLevel + (full - m_params.waterLevel) * shoal;
        if (land >= y)
            return false;
        outY = y;
        return true;
    }

} // namespace Dark
