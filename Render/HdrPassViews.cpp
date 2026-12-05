#include "Render/HdrPassViews.h"

#include "Core/Log.h"
#include "Render/EnhancedBarrierEmitter.h"
#include "Render/HdrDrawInputs.h"
#include "Render/LightingViews.h"
#include "Render/Renderer.h"
#include "Render/RgViews.h"

namespace Dark
{

    void bindHdr(Rg::PassContext& c, const Renderer& renderer, Rg::TextureHandle hdr)
    {
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rgRtv(c, hdr);
        c.cmd()->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        c.cmd()->RSSetViewports(1, &renderer.viewport());
        c.cmd()->RSSetScissorRects(1, &renderer.scissor());
    }

    void bindHdrDepthRead(Rg::PassContext& c, const Renderer& renderer, Rg::TextureHandle hdr, Rg::TextureHandle depth)
    {
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rgRtv(c, hdr);
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = cpuHandle(c.dsv(depth, true));
        c.cmd()->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        c.cmd()->RSSetViewports(1, &renderer.viewport());
        c.cmd()->RSSetScissorRects(1, &renderer.scissor());
    }

    void bindHdrDepthWrite(Rg::PassContext& c, const Renderer& renderer, Rg::TextureHandle hdr, Rg::TextureHandle depth)
    {
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rgRtv(c, hdr);
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = cpuHandle(c.dsv(depth, false));
        c.cmd()->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        c.cmd()->RSSetViewports(1, &renderer.viewport());
        c.cmd()->RSSetScissorRects(1, &renderer.scissor());
    }

    D3D12_CPU_DESCRIPTOR_HANDLE shadowSrv(const Rg::PassContext& c, const LightingViews& v, Rg::TextureHandle shadow)
    {
        return shadow.valid() ? rgSrvCpu(c, shadow) : v.shadow;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE localShadowSrv(const Rg::PassContext& c, const LightingViews& v, Rg::TextureHandle localShadow)
    {
        return localShadow.valid() ? rgSrvCpu(c, localShadow) : v.shadow;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE shadowTable(Rg::PassContext& c, const Renderer& renderer, Rg::TextureHandle shadow)
    {
        return rgTable(c, { shadowSrv(c, renderer.lightingViews(), shadow) });
    }

    void copyHdr(Rg::PassContext& c, const HdrCopyTargets& d)
    {
        c.cmd()->CopyResource(c.resource(d.copy), c.resource(d.hdr));
    }

    void copyHdrRegion(Rg::PassContext& c, const HdrCopyTargets& d, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
    {
        if (width == 0 || height == 0)
            return;
        ID3D12Resource* const dst = c.resource(d.copy);
        ID3D12Resource* const src = c.resource(d.hdr);
        if (!dst || !src)
            return;

        D3D12_TEXTURE_COPY_LOCATION dstLoc{};
        dstLoc.pResource        = dst;
        dstLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dstLoc.SubresourceIndex = 0;

        D3D12_TEXTURE_COPY_LOCATION srcLoc{};
        srcLoc.pResource        = src;
        srcLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        srcLoc.SubresourceIndex = 0;

        D3D12_BOX box{};
        box.left   = x;
        box.top    = y;
        box.right  = x + width;
        box.bottom = y + height;
        box.front  = 0;
        box.back   = 1;
        c.cmd()->CopyTextureRegion(&dstLoc, x, y, 0, &srcLoc, &box);
    }

    bool copyHdrSrvToRt(Rg::PassContext& c, Rg::TextureHandle src, Rg::TextureHandle dst)
    {
        ID3D12GraphicsCommandList* const cmd = c.cmd();
        ID3D12Resource* const            srcRes = c.resource(src);
        ID3D12Resource* const            dstRes = c.resource(dst);
        if (!cmd || !srcRes || !dstRes || srcRes == dstRes)
            return false;
        EnhancedBarrierList barriers(cmd);
        barriers.transition(srcRes, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barriers.transition(dstRes, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
        barriers.record();
        cmd->CopyResource(dstRes, srcRes);
        barriers.transition(srcRes, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        barriers.transition(dstRes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        return true;
    }

    void logMissingSceneTargets(const char* entry)
    {
        static bool logged = false;
        if (logged)
            return;
        logged = true;
        DE_LOG_ERROR(LogCategory::Render, "SceneRenderer: {} has no scene targets to draw into (logs once)", entry ? entry : "?");
    }

} // namespace Dark
