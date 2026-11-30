#pragma once

#include <cstdint>

namespace Dark
{

    enum class DebugFill : uint8_t
    {
        Solid = 0,
        Wireframe,
        Points,
    };

    struct DebugRenderState
    {
        DebugFill fill        = DebugFill::Solid;
        bool      lighting    = true;
        bool      localLights = true;
        bool      clouds      = false; // Fullscreen march of a volume that only covers part of the sky.
        bool      bloom       = true;
        bool      shadows     = true;
        bool      instancedStatic = true; // Solid static meshes and projectiles. Wire and points stay immediate.
        bool      instancedIndirect = true; // Cleared keeps DrawIndexedInstanced for those batches.
        bool      aces        = false; // Narkowicz display curve on HDR tonemap
        bool      motionBlur  = true;
        bool      taa         = true;
        bool      legacyUnormAlbedo = false; // pack albedo as raw UNORM (skip sRGB decode)
        bool      showAlbedoLinear  = false; // lighting-off: linear albedo in HDR, then saturate IEC
        bool      showAlbedoRaw     = false; // lighting albedo view (t0) = UNORM (no sRGB decode)
        bool      iblEnabled        = true; // AND with IblSettings.enabled and GpuIbl::isReady()
        int       iblDebug          = 0;    // 0 off, 1 irradiance, 2 prefiltered lod0, 3 LUT
        bool      ssaoEnabled       = false; // AND with GtaoSettings.enabled
        int       ssaoDebug         = 0;    // 0 off, 1 AoFull overlay tile
        bool      asyncCompute      = true;  // rg.asyncCompute: GTAO, auto-exposure, shadow cull and the GPU particle sim on the compute queue; without one, all stay on graphics
        bool      ssrEnabled        = true; // AND with SsrSettings.enabled
        int       ssrDebug          = 0;    // 0 off, 1 radiance, 2 confidence
        int       localShadowDebug  = 0;    // 0 off, 1 shadow factor, 2 face id (volume pass only)
        bool      shadowMapTiles    = false;
        bool      decalsEnabled     = false; // Struct stays false; 3D hosts turn it on after createSceneTargets() and own the checkbox.
        int       decalsDebug       = 0;     // 0 off, 1 wire volumes
        bool      gpuParticles      = true;  // Off: CPU Euler at or under 100000. Above that, no pool and no dispatch.
        bool      showWalkability   = false; // Translucent island mesh of the hunter walk bake.

        bool lightingActive() const { return lighting && !showAlbedoLinear; }

        void cycleFill();
    };

    const char* toString(DebugFill fill);

} // namespace Dark
