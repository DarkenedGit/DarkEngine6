#pragma once

#include "Assets/AssetHandle.h"
#include "Math/Color.h"
#include "Render/GpuIbl.h"
#include "Render/GpuMaterial.h"
#include "Render/GpuModel.h"
#include "Render/DescriptorRing.h"
#include "Render/PackedSrvHeap.h"
#include "Render/Texture2D.h"

#include <cstdint>
#include <d3d12.h>
#include <memory>
#include <unordered_map>
#include <vector>

namespace Dark
{

    class AssetManager;
    class DescriptorRingHeap;
    class Renderer;
    class Material;
    class Image;
    class Model;

    enum class CachedTextureReuse : uint8_t
    {
        Create = 0, // missing / invalid GPU — upload
        Reuse,      // valid GPU, same usage
        Conflict,   // valid GPU, different usage — keep first
    };

    inline CachedTextureReuse classifyCachedTextureReuse(bool gpuValid, Color::TextureUsage cachedUsage, Color::TextureUsage requestedUsage)
    {
        if (!gpuValid)
            return CachedTextureReuse::Create;
        return (cachedUsage == requestedUsage) ? CachedTextureReuse::Reuse : CachedTextureReuse::Conflict;
    }

    // GPU artifacts for interned CPU materials. Owns GpuMaterial heaps.
    class GpuResourceCache
    {
    public:
        explicit GpuResourceCache(Renderer& renderer);
        explicit GpuResourceCache(Renderer* renderer);
        ~GpuResourceCache();

        GpuResourceCache(const GpuResourceCache&)            = delete;
        GpuResourceCache& operator=(const GpuResourceCache&) = delete;

        bool ensureTexture(const AssetRef<Image>& image, Color::TextureUsage usage);
        bool ensureMaterial(const AssetRef<Material>& material);
        bool ensureModel(const AssetRef<Model>& model);
        // Upload when the GPU copy is missing or stale. A current copy does not take an AssetRef.
        bool retainMaterial(AssetManager& assets, const Material& material);
        bool retainModel(AssetManager& assets, const Model& model);
        bool ensureIbl(const AssetRef<Image>& hdrEquirect);
        // Holds the image whose cube descriptors are published to the lighting pass. collectUnused
        // would otherwise destroy that descriptor heap while the pass still copies from it.
        void retainBoundIbl(const AssetRef<Image>& image);

        std::shared_ptr<Texture2D> texture(AssetID imageId) const;
        GpuMaterial*               material(AssetID materialId) const;
        GpuModel*                  model(AssetID modelId) const;
        GpuIbl*                    ibl(AssetID imageId) const;
        AssetRef<Material>         cpuMaterial(AssetID materialId) const;

        const Texture2D* defaultNormal() const { return m_defaultNormal.get(); }
        const Texture2D* defaultOrm() const { return m_defaultOrm.get(); }
        const Texture2D* defaultEmissive() const { return m_defaultEmissive.get(); }
        const Texture2D* defaultUv() const { return m_defaultUv.get(); }
        const Texture2D* defaultTerrainAlbedo() const { return m_defaultTerrainAlbedo.get(); }
        const Texture2D* defaultTerrainOrm() const { return m_defaultTerrainOrm.get(); }

        bool ensureTerrainDefaults();
        const Texture2D* resolveMapOrDefault(const AssetRef<Image>& image, Color::TextureUsage usage, const Texture2D* fallback);

        void bindMaterial(ID3D12GraphicsCommandList* cmd, const Material& material, UINT albedoSrvRootIndex) const;
        void bindMaterial(ID3D12GraphicsCommandList* cmd, AssetID materialId, UINT albedoSrvRootIndex) const;

        // Patches every live material table, registered packed heap, and ring shadow slot.
        // Remembers the handle for later packs. Does not patch SceneBuffers, sky, or water.
        // Those descriptors may be bound by submitted work, so the patch runs after
        // Renderer::waitForGpu. Boot and load only: it stalls the frame.
        void setShadowSrv(D3D12_CPU_DESCRIPTOR_HANDLE shadowCpu);
        D3D12_CPU_DESCRIPTOR_HANDLE shadowSrv() const { return m_shadowCpu; }

        // Pack GpuMaterial albedo from cpuHandleRaw (true) vs cpuHandle (false, _SRGB).
        // Iterates interned materials only — not terrain splat tables.
        // Those slots may be bound by submitted work, so the patch runs after Renderer::waitForGpu.
        // Boot, load, and the debug toggle: it stalls the frame.
        void setAlbedoSamplingRaw(bool raw);

        // Drop entries whose CPU asset is gone. A live renderer keeps the GPU objects until
        // the graphics fence passes the frame they were dropped in (tickRetired). No device
        // destroys them now.
        void collectUnused();
        void tickRetired();
        void clear();

        // Non-asset heaps that still own a PackedSrvHeap. Pointer identity; caller unregisters before it moves.
        void registerPackedHeap(PackedSrvHeap* heap);
        void unregisterPackedHeap(PackedSrvHeap* heap);

        // Terrain material and tile shadow slots on the ring. `index` is the absolute descriptor.
        // A new slot copies the current shadow immediately (the table has not been submitted).
        void registerRingShadow(DescriptorRingHeap* ring, uint32_t index);
        void unregisterRingShadow(DescriptorRingHeap* ring, uint32_t index);

        struct Stats
        {
            uint32_t textures      = 0;
            uint32_t materials     = 0;
            uint32_t models        = 0;
            uint32_t packedHeaps   = 0;
            uint32_t shadowPatches = 0;
        };
        Stats stats() const;

    private:
        struct TexEntry
        {
            AssetWeakRef<Image>        cpu;
            std::shared_ptr<Texture2D> gpu;
            Color::TextureUsage        usage = Color::TextureUsage::Albedo;
        };
        struct MatEntry
        {
            AssetWeakRef<Material>       cpu;
            std::unique_ptr<GpuMaterial> gpu;
        };
        struct ModEntry
        {
            AssetWeakRef<Model>       cpu;
            std::unique_ptr<GpuModel> gpu;
        };
        struct IblEntry
        {
            AssetWeakRef<Image>     cpu;
            std::unique_ptr<GpuIbl> gpu;
        };

        bool ensureDefaultMaps();

        struct Retired
        {
            std::unique_ptr<GpuModel>    model;
            std::unique_ptr<GpuMaterial> material;
            std::shared_ptr<Texture2D>   texture;
            std::unique_ptr<GpuIbl>      ibl;
            uint64_t                     fenceValue = 0; // graphics fence value that must complete first
        };

        void hold(Retired retired);

        Renderer*                   m_renderer = nullptr;
        D3D12_CPU_DESCRIPTOR_HANDLE m_shadowCpu{};
        bool                        m_albedoSamplingRaw = false;
        std::unique_ptr<Texture2D>  m_defaultNormal;
        std::unique_ptr<Texture2D>  m_defaultOrm;
        std::unique_ptr<Texture2D>  m_defaultEmissive;
        std::unique_ptr<Texture2D>  m_defaultUv;
        std::unique_ptr<Texture2D>  m_defaultTerrainAlbedo;
        std::unique_ptr<Texture2D>  m_defaultTerrainOrm;
        std::unordered_map<AssetID, TexEntry> m_textures;
        std::unordered_map<AssetID, MatEntry> m_materials;
        std::unordered_map<AssetID, ModEntry> m_models;
        std::unordered_map<AssetID, IblEntry> m_ibl;
        struct RingShadowSlot
        {
            DescriptorRingHeap* ring  = nullptr;
            uint32_t            index = DescriptorRing::kInvalid;
        };

        AssetRef<Image>                       m_boundIbl;
        std::vector<PackedSrvHeap*>           m_packedHeaps;
        std::vector<RingShadowSlot>           m_ringShadows;
        std::vector<Retired>                  m_retired;
        uint32_t                              m_shadowPatches = 0;
    };

} // namespace Dark
