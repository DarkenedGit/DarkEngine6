#pragma once

#include "Assets/Image.h"
#include "Math/Color.h"
#include "Render/TextureMips.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>

#include <d3d12.h>
#include <wrl/client.h>
#include "Render/GpuAllocator.h"
#include "Render/PersistentSrvTable.h"

namespace Dark
{

    class Renderer;

    using Microsoft::WRL::ComPtr;

    // srvFmt is the eventual sampling format (UNORM_SRGB for sRGB 8-bit). Footprint is never TYPELESS.
    bool resolveTextureFormats(Color::ColorSpace space, ImageFormat imgFmt, DXGI_FORMAT& resourceFmt, DXGI_FORMAT& srvFmt, DXGI_FORMAT& footprintFmt);

    // GPU texture (default-heap) + SRV.
    // cpuHandle() is on a non-shader-visible heap so it is a legal CopyDescriptors source.
    // gpuHandle()/bind() use one persistent descriptor on the renderer ring, copied from cpuHandle().
    // bind() sets the root table. The ring heap is already bound on that command list.
    // TYPELESS color FLAG_NONE layout: slot 0 UNORM (cpuHandleRaw), slot 1 UNORM_SRGB (m_cpuHandleSrgb, private).
    // cpuHandle() is the sampling view: slot 1 _SRGB when present, else slot 0 UNORM.
    // The debug albedo switch patches material and terrain tables, not this slot. Hud/Data have no sRGB view.
    // Loaded from common image formats via WIC (PNG, JPEG, BMP, etc.).
    // Sampled uploads copy on the graphics queue and do not call waitForGpu.
    // Albedo, normal, ORM, data, HUD, and IBL equirect images get a full mip chain. The GPU builds it
    // from mip 0 when Renderer::gpuMipGenReady and the format has typed UAV stores; otherwise the CPU does.
    // Height, the BRDF LUT, fonts, and UAV targets stay one level.
    // Reloading deferReleases the previous resource. Dropping a texture the GPU
    // may still sample is the caller's deferRelease, same as Mesh.
    class Texture2D
    {
    public:
        Texture2D() = default;

        Texture2D(Texture2D&&) noexcept            = default;
        Texture2D& operator=(Texture2D&&) noexcept = default;

        Texture2D(const Texture2D&)            = delete;
        Texture2D& operator=(const Texture2D&) = delete;

        // Drop GPU objects after the queues that uploaded or sampled them have moved on.
        // Empty is a no-op. Same contract as Mesh::deferRelease.
        void deferRelease(Renderer& renderer);

        // Relinquish the resource without Release. After a timed-out fence wait the queue may
        // still reference it, so the destructor must not Release it. Descriptor heaps stay owned.
        void detach()
        {
            m_resource.detachWithoutRelease();
        }

        // Upload CPU pixels. Decode is Image (WIC lives there).
        bool createFromImage(Renderer& renderer, const Image& image, Color::TextureUsage usage);

        // HUD/particles: stack Image then createFromImage. Not interned in GpuResourceCache.
        bool createFromFile(Renderer& renderer, const std::filesystem::path& path, Color::TextureUsage usage);
        bool createFromMemory(Renderer& renderer, const void* bytes, size_t byteCount, Color::TextureUsage usage);
        bool createSolidColor(Renderer& renderer, uint8_t r, uint8_t g, uint8_t b, uint8_t a, Color::TextureUsage usage);
        bool createSoftCircle(Renderer& renderer, uint32_t size = 64, Color::TextureUsage usage = Color::TextureUsage::Data);
        bool createSoftStreak(Renderer& renderer, uint32_t size = 64, Color::TextureUsage usage = Color::TextureUsage::Data);
        bool createFromRGBA(Renderer& renderer, const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t rowPitchBytes, Color::TextureUsage usage);

        // Raw R32_FLOAT height field (rowPitchBytes usually width*4). No WIC. Always Linear.
        bool createFromR32Float(Renderer& renderer, const float* samples, uint32_t width, uint32_t height, uint32_t rowPitchBytes);

        // Bake-only UAV+SRV. ALLOW_UNORDERED_ACCESS on this resource only — not a flag on createFromRaw.
        // Empty (no CPU upload). Initial state UNORDERED_ACCESS. Null device / zero size → false.
        // Only into an empty Texture2D: one that already holds GPU objects → false, untouched.
        bool createUavR32Float(ID3D12Device* device, uint32_t width, uint32_t height);
        bool createUavRgba32Float(ID3D12Device* device, uint32_t width, uint32_t height);

        // RG float pairs uploaded as R16G16_FLOAT (BRDF LUT / IBL dummy). Always Linear.
        bool createFromRgFloat(Renderer& renderer, const float* rg, uint32_t width, uint32_t height, uint32_t rowPitchBytes);

        // SetGraphicsRootDescriptorTable for this SRV. The ring is already bound.
        void bind(ID3D12GraphicsCommandList* cmd, UINT rootParameterIndex) const;

        bool valid() const
        {
            return m_resource != nullptr;
        }
        uint32_t width() const
        {
            return m_width;
        }
        uint32_t height() const
        {
            return m_height;
        }
        uint32_t mipCount() const
        {
            return m_mipCount;
        }

        ID3D12Resource* resource() const
        {
            return m_resource.get();
        }
        ID3D12DescriptorHeap* srvHeap() const
        {
            return m_table.heap();
        }
        D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle() const
        {
            return m_cpuHandle;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE cpuHandleRaw() const
        {
            return m_cpuHandleRaw;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE cpuHandleUav() const
        {
            return m_cpuHandleUav;
        }
        D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle() const
        {
            return m_table.valid() ? m_table.gpu() : D3D12_GPU_DESCRIPTOR_HANDLE{};
        }

    private:
        // gpuMips other than None: levels is mip 0 only and the GPU builds the rest with that filter.
        bool createFromRaw(Renderer& renderer, const MipSource* levels, uint32_t levelCount, DXGI_FORMAT resourceFormat, DXGI_FORMAT srvFormat, DXGI_FORMAT footprintFormat,
                           uint32_t bytesPerPixel, MipFilter gpuMips = MipFilter::None);
        bool createUavTyped(ID3D12Device* device, uint32_t width, uint32_t height, DXGI_FORMAT format);

        GpuResource       m_resource;
        ComPtr<ID3D12DescriptorHeap> m_cpuSrvHeap; // FLAG_NONE — CopyDescriptors source (2 slots when TYPELESS color)
        PersistentSrvTable           m_table;     // one ring slot copied from cpuHandle(); UAV bakes leave this empty
        D3D12_CPU_DESCRIPTOR_HANDLE  m_cpuHandle{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_cpuHandleRaw{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_cpuHandleSrgb{};
        D3D12_CPU_DESCRIPTOR_HANDLE  m_cpuHandleUav{};
        uint32_t                     m_width    = 0;
        uint32_t                     m_height   = 0;
        uint32_t                     m_mipCount = 0;
    };

} // namespace Dark
