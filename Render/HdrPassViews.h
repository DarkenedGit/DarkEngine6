#pragma once

#include "Render/RenderGraph.h"

#include <cstdint>
#include <d3d12.h>

// Target binds and shadow tables for the passes that draw into the lit HDR image, shared by
// SceneRenderer and the domain render features.

namespace Dark
{

    class Renderer;
    struct HdrCopyTargets;
    struct LightingViews;

    // Graph views of HDR (and the depth target), with the viewport.
    void bindHdr(Rg::PassContext& c, const Renderer& renderer, Rg::TextureHandle hdr);
    void bindHdrDepthRead(Rg::PassContext& c, const Renderer& renderer, Rg::TextureHandle hdr, Rg::TextureHandle depth);
    void bindHdrDepthWrite(Rg::PassContext& c, const Renderer& renderer, Rg::TextureHandle hdr, Rg::TextureHandle depth);

    // `shadow` invalid: the null view (no shadow map this frame).
    D3D12_CPU_DESCRIPTOR_HANDLE shadowSrv(const Rg::PassContext& c, const LightingViews& v, Rg::TextureHandle shadow);
    // `localShadow` invalid or disabled: the null texture-array view (`v.shadow`), not `v.localShadow`
    // (that is the real atlas whenever LocalShadowSystem::create succeeded).
    D3D12_CPU_DESCRIPTOR_HANDLE localShadowSrv(const Rg::PassContext& c, const LightingViews& v, Rg::TextureHandle localShadow);
    D3D12_GPU_DESCRIPTOR_HANDLE shadowTable(Rg::PassContext& c, const Renderer& renderer, Rg::TextureHandle shadow);

    // Copies HDR into the entry's HDR copy (Underwater, game passes).
    void copyHdr(Rg::PassContext& c, const HdrCopyTargets& d);

    // Copies [x, x + width) x [y, y + height) of HDR into the same region of the copy.
    // Width or height 0, or a missing resource, records nothing.
    void copyHdrRegion(Rg::PassContext& c, const HdrCopyTargets& d, uint32_t x, uint32_t y, uint32_t width, uint32_t height);

    // Copies `src` (declared PixelSrv) onto `dst` (declared RenderTarget) and leaves both in
    // those states. For a ping-pong pass whose fullscreen draw cannot run: the new target has
    // no other writer. False when the list or either resource is missing; dst is then unwritten.
    bool copyHdrSrvToRt(Rg::PassContext& c, Rg::TextureHandle src, Rg::TextureHandle dst);

    // A list entry with no scene targets to draw into (logs once for all entries).
    void logMissingSceneTargets(const char* entry);

} // namespace Dark
