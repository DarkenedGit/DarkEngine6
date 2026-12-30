#pragma once

#include "Core/HrCheck.h"
#include "Core/Log.h"
#include "Math/Finite.h"
#include "Math/Vector3f.h"
#include "Render/EnhancedBarrierEmitter.h"
#include "Render/GpuAllocator.h"
#include "Render/GpuResourceCache.h"
#include "Render/MaterialSurface.h"
#include "Render/RenderItem.h"
#include "Render/Renderer.h"

#include <cstdint>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{
    using Microsoft::WRL::ComPtr;

    inline GpuAllocator* allocatorFrom(ID3D12Device* device, Renderer* retireTo)
    {
        if (retireTo)
        {
            if (GpuAllocator* allocator = retireTo->gpuAllocator())
                return allocator;
        }
        return GpuAllocator::fromDevice(device);
    }

    inline GpuResource createUpload(GpuAllocator& allocator, UINT64 bytes, const wchar_t* name)
    {
        GpuResource out;
        allocator.createBuffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, name, out);
        return out;
    }

    inline GpuResource createUpload(ID3D12Device* device, UINT64 bytes, const char* what, const wchar_t* name)
    {
        (void)what;
        return GpuAllocator::createBufferFromDevice(device, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, name, D3D12_RESOURCE_FLAG_NONE);
    }

    inline void fillBatchScalars(GpuResourceCache& gpu, AssetID material, MeshBatchConstants& cb)
    {
        MeshGBufferConstants surface{};
        if (const AssetRef<Material> mat = gpu.cpuMaterial(material))
            applyMaterialSurface(*mat, surface);
        else
        {
            surface.roughness     = 1.0f;
            surface.metallic      = 0.0f;
            surface.ao            = 1.0f;
            surface.normalScale   = 1.0f;
            surface.alphaCutoff   = 0.5f;
            surface.alphaModeMask = 0.0f;
        }
        cb.roughness     = surface.roughness;
        cb.metallic      = surface.metallic;
        cb.ao            = surface.ao;
        cb.normalScale   = surface.normalScale;
        cb.alphaCutoff   = surface.alphaCutoff;
        cb.alphaModeMask = surface.alphaModeMask;
    }

    inline void fillBlendAdditive(D3D12_GRAPHICS_PIPELINE_STATE_DESC& pso)
    {
        D3D12_RENDER_TARGET_BLEND_DESC& rt = pso.BlendState.RenderTarget[0];
        rt.BlendEnable                     = TRUE;
        rt.RenderTargetWriteMask           = D3D12_COLOR_WRITE_ENABLE_ALL;
        rt.SrcBlend                        = D3D12_BLEND_ONE;
        rt.DestBlend                       = D3D12_BLEND_ONE;
        rt.BlendOp                         = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha                   = D3D12_BLEND_ZERO;
        rt.DestBlendAlpha                  = D3D12_BLEND_ONE;
        rt.BlendOpAlpha                    = D3D12_BLEND_OP_ADD;
    }

    inline bool serializeRoot(const D3D12_ROOT_SIGNATURE_DESC& desc, const char* label, ComPtr<ID3DBlob>& blob)
    {
        ComPtr<ID3DBlob> err;
        if (FailedHr(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err), label))
        {
            if (err)
                DE_LOG_ERROR(LogCategory::Render, "{}: {}", label, static_cast<const char*>(err->GetBufferPointer()));
            return false;
        }
        return true;
    }

    // First character of the variable, or 0 when it is unset or empty.
    inline wchar_t envFlag(const wchar_t* name)
    {
        wchar_t value[8]{};
        if (GetEnvironmentVariableW(name, value, 8) == 0)
            return 0;
        return value[0];
    }

    inline double toMiB(uint64_t bytes)
    {
        return static_cast<double>(bytes) / (1024.0 * 1024.0);
    }

    inline void transitionBuffer(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
    {
        if (!cmd || !resource || before == after)
            return;
        recordTransition(cmd, resource, before, after);
    }

    inline std::string narrow(const wchar_t* s)
    {
        if (!s || !*s)
            return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 1)
            return {};
        std::string out(static_cast<size_t>(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
        return out;
    }

    inline Math::Vector3f finiteDir(const Math::Vector3f& dir)
    {
        if (!Math::finite3(dir) || dir.MagnitudeSqrd() <= 1.0e-8f)
            return Math::Vector3f(Math::Vector3f::Z_AXIS);
        Math::Vector3f n = dir;
        n.Normalize();
        return n;
    }
} // namespace Dark
