#pragma once

// RmlUi render interface on D3D12 (private to Ui/RmlUi*.cpp). Geometry, textures, scissor and clip
// masks are in RmlUiRender.cpp; layers, filters, gradients and box shadows in RmlUiRenderLayers.cpp.

#include "Render/DescriptorRing.h"
#include "Render/Texture2D.h"
#include "Ui/RmlUploadPool.h"

#include <d3d12.h>
#include <wrl/client.h>

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core/RenderInterface.h>
#pragma warning(pop)

#include <cstdint>
#include <vector>
#include "Render/GpuAllocator.h"

namespace Dark
{
class Renderer;
}

namespace RmlUiDetail
{

    using Microsoft::WRL::ComPtr;

    bool failedHr(HRESULT hr, const char* what);
    void setIdentity(float* m);

    // Column-major: index = column * 4 + row. out = a * b.
    void multiply(const float* a, const float* b, float* out);

    // Vertices then 32-bit indices in one pooled span.
    struct GeoSlot
    {
        bool                 live = false;
        Dark::Ui::UploadSpan span;
        UINT                 vertexBytes = 0;
        UINT                 indexCount  = 0;
    };

    struct TexSlot
    {
        bool                             live  = false;
        float                            flipV = 0.0f;
        Dark::Texture2D                  texture;
        Dark::GpuResource           copy;
        ComPtr<ID3D12DescriptorHeap>     srvHeap; // CPU-only source for the ring slot
        uint32_t                         ringOffset = Dark::DescriptorRing::kInvalid;
    };

    struct ShaderSlot
    {
        bool                 live = false;
        Dark::Ui::UploadSpan cb; // 256 bytes, 256-aligned for the root CBV
    };

    struct UploadPage
    {
        Dark::GpuResource    res;
        uint8_t*                  mapped = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu    = 0;
    };

    class RmlRender final : public Rml::RenderInterface
    {
    public:
        void setRenderer(Dark::Renderer* renderer) { m_renderer = renderer; }

        bool createPipeline(Dark::Renderer& renderer);

        void releaseGpu(Dark::Renderer& renderer);

        void begin(Dark::Renderer& renderer);

        void end();

        Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) override;

        void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture) override;

        void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;

        Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) override;

        Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions) override;

        void ReleaseTexture(Rml::TextureHandle texture) override;

        void EnableScissorRegion(bool enable) override;

        void SetScissorRegion(Rml::Rectanglei region) override;

        void SetTransform(const Rml::Matrix4f* transform) override;

        // Stencil lives on a UI-only D24S8 target. The scene depth stays D32_FLOAT with no stencil.
        void EnableClipMask(bool enable) override;

        void RenderToClipMask(Rml::ClipMaskOperation operation, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation) override;

        // Offscreen color targets for filter: blur and filter: opacity. Layer 0 stays the back buffer.
        Rml::LayerHandle PushLayer() override;

        void PopLayer() override;

        void CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination, Rml::BlendMode blend_mode, Rml::Span<const Rml::CompiledFilterHandle> filters) override;

        Rml::CompiledFilterHandle CompileFilter(const Rml::String& name, const Rml::Dictionary& parameters) override;

        void ReleaseFilter(Rml::CompiledFilterHandle filter) override;

        // func 0..5 matches PSGradient: linear, radial, conic, then the same three repeating.
        // Stop colors are already premultiplied. The constant buffer stays in upload memory.
        Rml::CompiledShaderHandle CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) override;

        void RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle) override;

        void ReleaseShader(Rml::CompiledShaderHandle shader) override;

        // Box-shadow bakes the current layer inside the scissor into a texture. Top-left stays top-left.
        Rml::TextureHandle SaveLayerAsTexture() override;

        // The mask decorator has already been drawn into the top layer. Keep a full-window copy; the layer is popped next.
        Rml::CompiledFilterHandle SaveLayerAsMaskImage() override;

    private:
        Rml::CompiledGeometryHandle allocGeo();

        Rml::TextureHandle allocTex(float flipV);

        // The span returns to the pool only after the frames that may draw it have finished.
        void releaseGeo(GeoSlot& slot);

        void releaseShaderSlot(ShaderSlot& slot);

        bool reserveUpload(uint64_t bytes, uint64_t align, Dark::Ui::UploadSpan& span, uint8_t*& cpu);

        D3D12_GPU_VIRTUAL_ADDRESS uploadAddress(const Dark::Ui::UploadSpan& span) const;

        void setGeometryViews(const GeoSlot& slot);

        static void releaseTex(Dark::Renderer& renderer, TexSlot& slot);

        enum class MaskDraw
        {
            None,
            Replace,
            Increment
        };

        bool createExtraPso(ID3D12Device* device, ID3DBlob* vs, ID3DBlob* ps, const D3D12_INPUT_ELEMENT_DESC* layout, UINT8 colorWrite,
            const D3D12_DEPTH_STENCIL_DESC& depth, ComPtr<ID3D12PipelineState>& out, const wchar_t* name);

        bool createFullPso(ID3D12Device* device, ID3DBlob* vs, ID3DBlob* ps, bool blend, bool stencil, ComPtr<ID3D12PipelineState>& out, const wchar_t* name);

        bool ensureStencil();

        void bindStencilTarget();

        void bindColorTarget();

        void bindLayerHandle(Rml::LayerHandle handle, bool withStencil);

        void bindLayerSlot(int slot, bool withStencil);

        void bindPost(int index);

        // Declared before the methods that name them. MSVC parses an in-class signature before later nested types.
        static constexpr int kLayerSlots = 4;

        struct LayerTex
        {
            Dark::GpuResource           res;
            D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
            D3D12_CPU_DESCRIPTOR_HANDLE srv{}; // FLAG_NONE; drawFull copies it into a frame table
        };

        struct FilterSlot
        {
            bool  live    = false;
            bool  blur    = false;
            bool  mask    = false;
            bool  color   = false;
            bool  drop    = false;
            float sigma   = 0.0f;
            float opacity = 1.0f;
            float dropX   = 0.0f;
            float dropY   = 0.0f;
            float dropColor[4]{};
            float colorMatrix[16]{};
        };

        void toRenderTarget(LayerTex& layer);

        void toShaderResource(LayerTex& layer);

        // backdrop-filter reads the back buffer. It is bound as a render target, so copy it before sampling.
        bool copyBackBuffer();

        void drawFull(LayerTex& source, ID3D12PipelineState* pso, float opacity, float texelX, float texelY, const float weights[8],
            LayerTex* mask = nullptr, const float* colorMatrix = nullptr);

        LayerTex* layerByHandle(Rml::LayerHandle handle);

        bool ensureLayers();

        bool createLayerTex(ID3D12Device* device, LayerTex& layer, int slot, UINT w, UINT h);

        void releaseLayerTextures(Dark::Renderer& renderer);

        static void releaseOneLayer(Dark::Renderer& renderer, LayerTex& layer);

        void clearStencil(UINT8 value);

        D3D12_RECT scissorRect() const;

        void applyScissor();

        Dark::Renderer*        m_renderer       = nullptr;
        ID3D12GraphicsCommandList* m_cmd        = nullptr;
        ComPtr<ID3D12RootSignature> m_root;
        ComPtr<ID3D12PipelineState> m_pso;
        ComPtr<ID3D12PipelineState> m_psoClip;
        ComPtr<ID3D12PipelineState> m_psoMaskReplace;
        ComPtr<ID3D12PipelineState> m_psoMaskIncr;
        Dark::GpuResource      m_stencil;
        ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
        D3D12_CPU_DESCRIPTOR_HANDLE m_dsvCpu{};
        Dark::Texture2D        m_white;
        std::vector<GeoSlot>   m_geometry;
        Dark::Ui::UploadPool    m_upload;
        std::vector<UploadPage> m_uploadPages;
        std::vector<uint32_t>   m_freedPages;
        std::vector<TexSlot>   m_textures;
        float                  m_projection[16]{};
        float                  m_transform[16]{};
        Rml::Rectanglei        m_region{};
        int                    m_viewW          = 1;
        int                    m_viewH          = 1;
        bool                   m_scissorEnabled = false;
        bool                   m_clipOn         = false;
        MaskDraw               m_maskDraw       = MaskDraw::None;
        UINT                   m_stencilRef     = 0;
        UINT                   m_maskWriteRef   = 0;
        UINT                   m_stencilW       = 0;
        UINT                   m_stencilH       = 0;
        UINT                   m_stencilFailW   = 0;
        UINT                   m_stencilFailH   = 0;

        LayerTex                     m_layers[kLayerSlots]{};
        LayerTex                     m_post[2]{};
        LayerTex                     m_backdrop{};
        LayerTex                     m_mask{};
        ComPtr<ID3D12PipelineState>  m_psoFullComposite;
        ComPtr<ID3D12PipelineState>  m_psoFullCopy;
        ComPtr<ID3D12PipelineState>  m_psoFullBlur;
        ComPtr<ID3D12PipelineState>  m_psoFullCompositeClip;
        ComPtr<ID3D12PipelineState>  m_psoFullMask;
        ComPtr<ID3D12PipelineState>  m_psoFullColor;
        ComPtr<ID3D12PipelineState>  m_psoFullDrop;
        ComPtr<ID3D12PipelineState>  m_psoGradient;
        ComPtr<ID3D12PipelineState>  m_psoGradientClip;
        ComPtr<ID3D12DescriptorHeap> m_layerRtvHeap;
        ComPtr<ID3D12DescriptorHeap> m_layerSrvHeap;
        std::vector<FilterSlot>      m_filters;
        std::vector<ShaderSlot>      m_shaders;
        UINT                         m_layerRtvStride = 0;
        UINT                         m_layerSrvStride = 0;
        UINT                         m_layerW         = 0;
        UINT                         m_layerH         = 0;
        UINT                         m_layerFailW     = 0;
        UINT                         m_layerFailH     = 0;
        int                          m_layerCount     = 0;
        bool                         m_loggedLayerLimit  = false;
        bool                         m_loggedLayerSource = false;
        bool                         m_loggedShadow      = false;
        bool                         m_loggedShadowFail  = false;
        bool                         m_loggedBackdrop     = false;
        bool                         m_loggedBackdropFail = false;
        bool                         m_loggedMask         = false;
        bool                         m_loggedMaskFail     = false;
        bool                         m_loggedColor        = false;
        bool                         m_loggedColorCap     = false;
        bool                         m_loggedDrop         = false;
        bool                         m_loggedGradientCap     = false;
        bool                         m_loggedGradientBuf     = false;
        int                          m_gradientCompileLogs   = 0;
        bool                         m_loggedGradientDraw    = false;
    };

} // namespace RmlUiDetail
