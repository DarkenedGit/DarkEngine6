#include "Ui/RmlUiRender.h"
#include "Render/GpuAllocator.h"

#include "Core/Log.h"
#include "Render/EnhancedBarrierEmitter.h"
#include "Render/DescriptorRingHeap.h"
#include "Render/Renderer.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core.h>
#include <utility>
#pragma warning(pop)

namespace RmlUiDetail
{

    namespace
    {

        // Wider than one texel when sigma exceeds a single 7-tap pass. Tap i lands at i * step texels.
        void blurKernel(float sigma, float& step, float weights[8])
        {
            step = 1.0f;
            if (sigma > 3.0f)
                step = sigma / 3.0f;
            float norm = 0.0f;
            for (int i = 0; i < 8; ++i)
            {
                const float x = static_cast<float>(i) * step;
                if (sigma < 0.1f)
                    weights[i] = (i == 0) ? 1.0f : 0.0f;
                else
                    weights[i] = std::exp(-(x * x) / (2.0f * sigma * sigma));
                norm += (i == 0 ? 1.0f : 2.0f) * weights[i];
            }
            if (norm > 0.0f)
            {
                for (int i = 0; i < 8; ++i)
                    weights[i] /= norm;
            }
        }

        // Matches cbuffer RmlGradient (b1) in content/shaders/RmlUi.hlsl. The upload is 256 bytes.
        struct GradientCb
        {
            float meta[4];
            float vector[4];
            float pos0[4];
            float pos1[4];
            float color[8][4];
        };

        static_assert(sizeof(GradientCb) == 192, "Rml gradient constant buffer");

        // Column-major, matching Rml::Matrix4f and HLSL mul(matrix, color). The constant column is scaled by alpha.
        bool makeColorMatrix(const Rml::String& name, const Rml::Dictionary& parameters, float out[16])
        {
            Rml::Matrix4f matrix = Rml::Matrix4f::Identity();
            if (name == "brightness")
            {
                const float value = Rml::Get(parameters, "value", 1.0f);
                matrix            = Rml::Matrix4f::Diag(value, value, value, 1.0f);
            }
            else if (name == "contrast")
            {
                const float value    = Rml::Get(parameters, "value", 1.0f);
                const float grayness = 0.5f - 0.5f * value;
                matrix               = Rml::Matrix4f::Diag(value, value, value, 1.0f);
                matrix.SetColumn(3, Rml::Vector4f(grayness, grayness, grayness, 1.0f));
            }
            else if (name == "invert")
            {
                const float value    = Rml::Math::Clamp(Rml::Get(parameters, "value", 1.0f), 0.0f, 1.0f);
                const float inverted = 1.0f - 2.0f * value;
                matrix               = Rml::Matrix4f::Diag(inverted, inverted, inverted, 1.0f);
                matrix.SetColumn(3, Rml::Vector4f(value, value, value, 1.0f));
            }
            else if (name == "grayscale")
            {
                const float value     = Rml::Get(parameters, "value", 1.0f);
                const float rev       = 1.0f - value;
                const Rml::Vector3f g = value * Rml::Vector3f(0.2126f, 0.7152f, 0.0722f);
                matrix                = Rml::Matrix4f::FromRows({ g.x + rev, g.y, g.z, 0.0f }, { g.x, g.y + rev, g.z, 0.0f }, { g.x, g.y, g.z + rev, 0.0f },
                    { 0.0f, 0.0f, 0.0f, 1.0f });
            }
            else if (name == "sepia")
            {
                const float value       = Rml::Get(parameters, "value", 1.0f);
                const float rev         = 1.0f - value;
                const Rml::Vector3f rMix = value * Rml::Vector3f(0.393f, 0.769f, 0.189f);
                const Rml::Vector3f gMix = value * Rml::Vector3f(0.349f, 0.686f, 0.168f);
                const Rml::Vector3f bMix = value * Rml::Vector3f(0.272f, 0.534f, 0.131f);
                matrix = Rml::Matrix4f::FromRows({ rMix.x + rev, rMix.y, rMix.z, 0.0f }, { gMix.x, gMix.y + rev, gMix.z, 0.0f },
                    { bMix.x, bMix.y, bMix.z + rev, 0.0f }, { 0.0f, 0.0f, 0.0f, 1.0f });
            }
            else if (name == "hue-rotate")
            {
                const float value = Rml::Get(parameters, "value", 1.0f);
                const float s     = Rml::Math::Sin(value);
                const float c     = Rml::Math::Cos(value);
                matrix            = Rml::Matrix4f::FromRows(
                    { 0.213f + 0.787f * c - 0.213f * s, 0.715f - 0.715f * c - 0.715f * s, 0.072f - 0.072f * c + 0.928f * s, 0.0f },
                    { 0.213f - 0.213f * c + 0.143f * s, 0.715f + 0.285f * c + 0.140f * s, 0.072f - 0.072f * c - 0.283f * s, 0.0f },
                    { 0.213f - 0.213f * c - 0.787f * s, 0.715f - 0.715f * c + 0.715f * s, 0.072f + 0.928f * c + 0.072f * s, 0.0f },
                    { 0.0f, 0.0f, 0.0f, 1.0f });
            }
            else if (name == "saturate")
            {
                const float value = Rml::Get(parameters, "value", 1.0f);
                matrix            = Rml::Matrix4f::FromRows(
                    { 0.213f + 0.787f * value, 0.715f - 0.715f * value, 0.072f - 0.072f * value, 0.0f },
                    { 0.213f - 0.213f * value, 0.715f + 0.285f * value, 0.072f - 0.072f * value, 0.0f },
                    { 0.213f - 0.213f * value, 0.715f - 0.715f * value, 0.072f + 0.928f * value, 0.0f }, { 0.0f, 0.0f, 0.0f, 1.0f });
            }
            else
                return false;

            static_assert(sizeof(Rml::Matrix4f) == sizeof(float) * 16, "Rml color matrix");
            std::memcpy(out, matrix.data(), sizeof(float) * 16);
            return true;
        }

    } // namespace

    Rml::LayerHandle RmlRender::PushLayer()
    {
        if (!m_cmd || !m_psoFullBlur || !ensureLayers() || m_layerCount >= kLayerSlots)
        {
            if (!m_loggedLayerLimit)
            {
                m_loggedLayerLimit = true;
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi layer push failed");
            }
            return 0;
        }
        const int slot = m_layerCount++;
        LayerTex& layer = m_layers[slot];
        toRenderTarget(layer);
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = (m_clipOn && m_dsvCpu.ptr != 0) ? m_dsvCpu : D3D12_CPU_DESCRIPTOR_HANDLE{};
        m_cmd->OMSetRenderTargets(1, &layer.rtv, FALSE, dsv.ptr != 0 ? &dsv : nullptr);
        // Must match the clear value stored on the layer texture (warning #820).
        const float clearColor[4] = {};
        m_cmd->ClearRenderTargetView(layer.rtv, clearColor, 0, nullptr);
        return static_cast<Rml::LayerHandle>(slot + 1);
    }

    void RmlRender::PopLayer()
    {
        if (m_layerCount > 0)
            --m_layerCount;
        bindColorTarget();
    }

    void RmlRender::CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination, Rml::BlendMode blend_mode, Rml::Span<const Rml::CompiledFilterHandle> filters)
    {
        if (!m_cmd || !m_psoFullComposite)
            return;
        LayerTex* src = nullptr;
        if (source == 0)
        {
            if (!copyBackBuffer())
            {
                if (!m_loggedBackdropFail)
                {
                    m_loggedBackdropFail = true;
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi backdrop copy failed");
                }
                return;
            }
            src = &m_backdrop;
            if (!m_loggedBackdrop)
            {
                m_loggedBackdrop = true;
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi backdrop copy {}x{}", m_layerW, m_layerH);
            }
        }
        else
            src = layerByHandle(source);
        if (!src)
        {
            if (!m_loggedLayerSource)
            {
                m_loggedLayerSource = true;
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi layer source is the back buffer");
            }
            return;
        }

        // 0 blur, 1 color matrix, 2 mask, 3 drop shadow. Applied in stylesheet order.
        struct Pass
        {
            int          kind   = 0;
            float        sigma  = 0.0f;
            float        ox     = 0.0f;
            float        oy     = 0.0f;
            float        color[4]{};
            const float* matrix = nullptr;
        };
        Pass  passes[8];
        int   passCount = 0;
        float opacity   = 1.0f;
        bool  dropped   = false;
        for (Rml::CompiledFilterHandle handle : filters)
        {
            if (handle == 0 || handle > m_filters.size())
                continue;
            const FilterSlot& slot = m_filters[static_cast<size_t>(handle - 1)];
            if (!slot.live)
                continue;
            if (slot.mask)
            {
                if (!m_psoFullMask || !m_mask.res)
                {
                    if (!m_loggedMaskFail)
                    {
                        m_loggedMaskFail = true;
                        DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi mask image failed");
                    }
                    continue;
                }
                if (passCount >= 8)
                {
                    dropped = true;
                    continue;
                }
                passes[passCount++].kind = 2;
            }
            else if (slot.blur)
            {
                if (slot.sigma < 0.1f || !m_psoFullBlur)
                    continue;
                if (passCount >= 8)
                {
                    dropped = true;
                    continue;
                }
                passes[passCount].kind  = 0;
                passes[passCount].sigma = slot.sigma;
                ++passCount;
            }
            else if (slot.color)
            {
                if (!m_psoFullColor)
                    continue;
                if (passCount >= 8)
                {
                    dropped = true;
                    continue;
                }
                passes[passCount].kind   = 1;
                passes[passCount].matrix = slot.colorMatrix;
                ++passCount;
            }
            else if (slot.drop)
            {
                if (!m_psoFullDrop)
                    continue;
                if (passCount >= 8)
                {
                    dropped = true;
                    continue;
                }
                passes[passCount].kind  = 3;
                passes[passCount].sigma = slot.sigma;
                passes[passCount].ox    = slot.dropX;
                passes[passCount].oy    = slot.dropY;
                std::memcpy(passes[passCount].color, slot.dropColor, sizeof(float) * 4);
                ++passCount;
            }
            else
                opacity *= slot.opacity;
        }
        if (dropped && !m_loggedColorCap)
        {
            m_loggedColorCap = true;
            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi color matrix keeps 8");
        }

        ID3D12PipelineState* composite = m_psoFullComposite.Get();
        const bool           clipDest  = m_clipOn && blend_mode != Rml::BlendMode::Replace && m_psoFullCompositeClip;
        if (blend_mode == Rml::BlendMode::Replace)
            composite = m_psoFullCopy.Get();
        else if (clipDest)
            composite = m_psoFullCompositeClip.Get();

        const float zeroWeights[8] = {};
        const float invW           = m_viewW > 0 ? 1.0f / static_cast<float>(m_viewW) : 1.0f;
        const float invH           = m_viewH > 0 ? 1.0f / static_cast<float>(m_viewH) : 1.0f;
        LayerTex*   current        = src;
        for (int i = 0; i < passCount; ++i)
        {
            const Pass& pass = passes[i];
            if (pass.kind == 0)
            {
                float step       = 1.0f;
                float weights[8] = {};
                blurKernel(pass.sigma, step, weights);
                if (current == &m_post[1])
                {
                    bindPost(0);
                    drawFull(*current, m_psoFullBlur.Get(), 1.0f, step * invW, 0.0f, weights);
                    bindPost(1);
                    drawFull(m_post[0], m_psoFullBlur.Get(), 1.0f, 0.0f, step * invH, weights);
                    current = &m_post[1];
                }
                else
                {
                    bindPost(1);
                    drawFull(*current, m_psoFullBlur.Get(), 1.0f, step * invW, 0.0f, weights);
                    bindPost(0);
                    drawFull(m_post[1], m_psoFullBlur.Get(), 1.0f, 0.0f, step * invH, weights);
                    current = &m_post[0];
                }
            }
            else if (pass.kind == 1)
            {
                const int dest = (current == &m_post[0]) ? 1 : 0;
                bindPost(dest);
                drawFull(*current, m_psoFullColor.Get(), 1.0f, 0.0f, 0.0f, zeroWeights, nullptr, pass.matrix);
                current = &m_post[dest];
            }
            else if (pass.kind == 3)
            {
                // Shadow from the element alpha, then the element blended back on top. A post-target source
                // cannot also be the blur temp, so that chain skips the blur and keeps a hard shadow.
                LayerTex* element       = current;
                const bool elementIsPost = element == &m_post[0] || element == &m_post[1];
                const int shadowIndex   = (element == &m_post[0]) ? 1 : 0;
                float     shadowColor[8] = {};
                std::memcpy(shadowColor, pass.color, sizeof(float) * 4);
                bindPost(shadowIndex);
                drawFull(*element, m_psoFullDrop.Get(), 1.0f, -pass.ox * invW, -pass.oy * invH, shadowColor);
                LayerTex* shadow = &m_post[shadowIndex];
                if (pass.sigma >= 0.5f && m_psoFullBlur && !elementIsPost)
                {
                    float step         = 1.0f;
                    float blurWeights[8] = {};
                    blurKernel(pass.sigma, step, blurWeights);
                    if (shadow == &m_post[1])
                    {
                        bindPost(0);
                        drawFull(*shadow, m_psoFullBlur.Get(), 1.0f, step * invW, 0.0f, blurWeights);
                        bindPost(1);
                        drawFull(m_post[0], m_psoFullBlur.Get(), 1.0f, 0.0f, step * invH, blurWeights);
                        shadow = &m_post[1];
                    }
                    else
                    {
                        bindPost(1);
                        drawFull(*shadow, m_psoFullBlur.Get(), 1.0f, step * invW, 0.0f, blurWeights);
                        bindPost(0);
                        drawFull(m_post[1], m_psoFullBlur.Get(), 1.0f, 0.0f, step * invH, blurWeights);
                        shadow = &m_post[0];
                    }
                }
                bindPost(shadow == &m_post[0] ? 0 : 1);
                drawFull(*element, m_psoFullComposite.Get(), 1.0f, 0.0f, 0.0f, zeroWeights);
                current = shadow;
            }
            else
            {
                const int dest = (current == &m_post[0]) ? 1 : 0;
                bindPost(dest);
                drawFull(*current, m_psoFullMask.Get(), 1.0f, 0.0f, 0.0f, zeroWeights, &m_mask);
                current = &m_post[dest];
            }
        }
        bindLayerHandle(destination, clipDest);
        drawFull(*current, composite, opacity, 0.0f, 0.0f, zeroWeights);
        bindColorTarget();
    }

    Rml::CompiledFilterHandle RmlRender::CompileFilter(const Rml::String& name, const Rml::Dictionary& parameters)
    {
        FilterSlot slot{};
        slot.live = true;
        if (name == "blur")
        {
            slot.blur  = true;
            slot.sigma = Rml::Get(parameters, "sigma", 1.0f);
        }
        else if (name == "opacity")
        {
            slot.opacity = Rml::Get(parameters, "value", 1.0f);
        }
        else if (name == "drop-shadow")
        {
            if (!m_psoFullDrop)
                return 0;
            slot.drop  = true;
            slot.sigma = Rml::Get(parameters, "sigma", 0.0f);
            const Rml::Vector2f offset = Rml::Get(parameters, "offset", Rml::Vector2f(0.0f));
            slot.dropX = offset.x;
            slot.dropY = offset.y;
            const Rml::ColourbPremultiplied premul = Rml::Get(parameters, "color", Rml::Colourb()).ToPremultiplied();
            slot.dropColor[0] = static_cast<float>(premul.red) / 255.0f;
            slot.dropColor[1] = static_cast<float>(premul.green) / 255.0f;
            slot.dropColor[2] = static_cast<float>(premul.blue) / 255.0f;
            slot.dropColor[3] = static_cast<float>(premul.alpha) / 255.0f;
            if (!m_loggedDrop)
            {
                m_loggedDrop = true;
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi drop shadow");
            }
        }
        else if (m_psoFullColor && makeColorMatrix(name, parameters, slot.colorMatrix))
        {
            slot.color = true;
            if (!m_loggedColor)
            {
                m_loggedColor = true;
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi color matrix {}", name);
            }
        }
        else
            return 0;

        for (size_t i = 0; i < m_filters.size(); ++i)
        {
            if (!m_filters[i].live)
            {
                m_filters[i] = slot;
                return static_cast<Rml::CompiledFilterHandle>(i + 1);
            }
        }
        m_filters.push_back(slot);
        return static_cast<Rml::CompiledFilterHandle>(m_filters.size());
    }

    void RmlRender::ReleaseFilter(Rml::CompiledFilterHandle filter)
    {
        if (filter == 0 || filter > m_filters.size())
            return;
        m_filters[static_cast<size_t>(filter - 1)] = FilterSlot{};
    }

    Rml::CompiledShaderHandle RmlRender::CompileShader(const Rml::String& name, const Rml::Dictionary& parameters)
    {
        if (!m_renderer || !m_renderer->device() || !m_psoGradient)
            return 0;

        int           func = -1;
        Rml::Vector2f p(0.0f, 0.0f);
        Rml::Vector2f v(0.0f, 0.0f);
        if (name == "linear-gradient")
        {
            const bool repeating = Rml::Get(parameters, "repeating", false);
            func                 = repeating ? 3 : 0;
            p                    = Rml::Get(parameters, "p0", Rml::Vector2f(0.0f));
            v                    = Rml::Get(parameters, "p1", Rml::Vector2f(0.0f)) - p;
        }
        else if (name == "radial-gradient")
        {
            const bool repeating       = Rml::Get(parameters, "repeating", false);
            func                       = repeating ? 4 : 1;
            p                          = Rml::Get(parameters, "center", Rml::Vector2f(0.0f));
            const Rml::Vector2f radius = Rml::Get(parameters, "radius", Rml::Vector2f(1.0f));
            v.x                        = std::fabs(radius.x) > 1.0e-6f ? 1.0f / radius.x : 0.0f;
            v.y                        = std::fabs(radius.y) > 1.0e-6f ? 1.0f / radius.y : 0.0f;
        }
        else if (name == "conic-gradient")
        {
            const bool repeating = Rml::Get(parameters, "repeating", false);
            func                 = repeating ? 5 : 2;
            p                    = Rml::Get(parameters, "center", Rml::Vector2f(0.0f));
            const float angle    = Rml::Get(parameters, "angle", 0.0f);
            v.x                  = Rml::Math::Cos(angle);
            v.y                  = Rml::Math::Sin(angle);
        }
        else
            return 0;

        const Rml::Variant* stopsValue = Rml::GetIf(parameters, "color_stop_list");
        if (!stopsValue || stopsValue->GetType() != Rml::Variant::COLORSTOPLIST)
            return 0;
        const Rml::ColorStopList& stops = stopsValue->GetReference<Rml::ColorStopList>();
        int                       count = static_cast<int>(stops.size());
        if (count <= 0)
            return 0;
        if (count > 8)
        {
            if (!m_loggedGradientCap)
            {
                m_loggedGradientCap = true;
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi gradient keeps 8 stops");
            }
            count = 8;
        }

        GradientCb cb{};
        cb.meta[0]   = static_cast<float>(func);
        cb.meta[1]   = static_cast<float>(count);
        cb.meta[2]   = p.x;
        cb.meta[3]   = p.y;
        cb.vector[0] = v.x;
        cb.vector[1] = v.y;
        constexpr float scale = 1.0f / 255.0f;
        for (int i = 0; i < count; ++i)
        {
            const Rml::ColorStop& stop = stops[static_cast<size_t>(i)];
            float*                pos  = (i < 4) ? cb.pos0 : cb.pos1;
            pos[i & 3]                 = stop.position.number;
            float* color               = cb.color[i];
            color[0]                   = static_cast<float>(stop.color.red) * scale;
            color[1]                   = static_cast<float>(stop.color.green) * scale;
            color[2]                   = static_cast<float>(stop.color.blue) * scale;
            color[3]                   = static_cast<float>(stop.color.alpha) * scale;
        }

        Dark::Ui::UploadSpan upload;
        uint8_t*             cpu = nullptr;
        if (!reserveUpload(256, 256, upload, cpu))
        {
            if (!m_loggedGradientBuf)
            {
                m_loggedGradientBuf = true;
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi gradient buffer failed");
            }
            return 0;
        }
        std::memset(cpu, 0, 256);
        std::memcpy(cpu, &cb, sizeof(cb));
        if (m_gradientCompileLogs < 4)
        {
            ++m_gradientCompileLogs;
            DE_LOG_INFO(Dark::LogCategory::Render,
                "RmlUi gradient shader {} stops {} color {:.2f} {:.2f} {:.2f} {:.2f} p {:.1f} {:.1f} v {:.1f} {:.1f}",
                name, count, cb.color[0][0], cb.color[0][1], cb.color[0][2], cb.color[0][3], p.x, p.y, v.x, v.y);
        }

        ShaderSlot stored{};
        stored.live = true;
        stored.cb   = upload;
        for (size_t i = 0; i < m_shaders.size(); ++i)
        {
            if (!m_shaders[i].live)
            {
                m_shaders[i] = std::move(stored);
                return static_cast<Rml::CompiledShaderHandle>(i + 1);
            }
        }
        m_shaders.push_back(std::move(stored));
        return static_cast<Rml::CompiledShaderHandle>(m_shaders.size());
    }

    void RmlRender::RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle)
    {
        if (!m_loggedGradientDraw)
        {
            m_loggedGradientDraw = true;
            UINT indices = 0;
            if (geometry != 0 && geometry <= m_geometry.size())
                indices = m_geometry[static_cast<size_t>(geometry - 1)].indexCount;
            DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi gradient draw shader {} geometry {} indices {} clip {} cmd {}",
                static_cast<unsigned>(shader), static_cast<unsigned>(geometry), indices, m_clipOn ? 1 : 0, m_cmd ? 1 : 0);
        }
        if (!m_cmd || !m_root || shader == 0 || shader > m_shaders.size() || geometry == 0 || geometry > m_geometry.size())
            return;
        const ShaderSlot& compiled = m_shaders[static_cast<size_t>(shader - 1)];
        GeoSlot&          slot     = m_geometry[static_cast<size_t>(geometry - 1)];
        if (!compiled.live || !compiled.cb.valid() || !slot.live || !slot.span.valid() || slot.indexCount == 0)
            return;

        ID3D12PipelineState* pso = m_clipOn ? m_psoGradientClip.Get() : m_psoGradient.Get();
        if (!pso)
            return;

        float translate[16];
        setIdentity(translate);
        translate[12] = translation.x;
        translate[13] = translation.y;
        float world[16];
        multiply(m_transform, translate, world);
        float finalM[16];
        multiply(m_projection, world, finalM);

        float constants[17];
        std::memcpy(constants, finalM, sizeof(finalM));
        constants[16] = 0.0f;

        // The ring is already bound. Bind the white SRV, then the root CBV.
        m_cmd->SetGraphicsRootSignature(m_root.Get());
        m_cmd->SetPipelineState(pso);
        if (m_clipOn)
            m_cmd->OMSetStencilRef(m_stencilRef);
        m_cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if (m_white.valid())
            m_white.bind(m_cmd, 1);
        m_cmd->SetGraphicsRoot32BitConstants(0, 17, constants, 0);
        m_cmd->SetGraphicsRootConstantBufferView(2, uploadAddress(compiled.cb));

        setGeometryViews(slot);
        m_cmd->DrawIndexedInstanced(slot.indexCount, 1, 0, 0, 0);
    }

    void RmlRender::ReleaseShader(Rml::CompiledShaderHandle shader)
    {
        if (!m_renderer || shader == 0 || shader > m_shaders.size())
            return;
        releaseShaderSlot(m_shaders[static_cast<size_t>(shader - 1)]);
    }

    Rml::TextureHandle RmlRender::SaveLayerAsTexture()
    {
        if (!m_cmd || !m_renderer || !m_renderer->device() || m_layerCount <= 0)
        {
            if (!m_loggedShadowFail)
            {
                m_loggedShadowFail = true;
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi box shadow texture failed");
            }
            return 0;
        }
        LayerTex& layer = m_layers[m_layerCount - 1];
        if (!layer.res)
            return 0;

        const D3D12_RECT region = scissorRect();
        const UINT       w      = static_cast<UINT>(region.right - region.left);
        const UINT       h      = static_cast<UINT>(region.bottom - region.top);
        if (w == 0 || h == 0)
            return 0;

        ID3D12Device* device = m_renderer->device();
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width            = w;
        desc.Height           = h;
        desc.DepthOrArraySize = 1;
        desc.MipLevels        = 1;
        desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;

        Dark::GpuResource copy = Dark::GpuAllocator::createTextureFromDevice(device, desc, D3D12_RESOURCE_STATE_COMMON, nullptr, L"DE.RmlUiBoxShadow");
        if (!copy)
            return 0;
        Dark::trackResource(copy.get(), D3D12_RESOURCE_STATE_COMMON);

        D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc{};
        srvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        srvHeapDesc.NumDescriptors = 1;
        srvHeapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        ComPtr<ID3D12DescriptorHeap> srvHeap;
        if (failedHr(device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&srvHeap)), "RmlUi box shadow srv"))
        {
            Dark::forgetResource(copy.get());
            m_renderer->deferRelease(std::move(copy));
            return 0;
        }
        srvHeap->SetName(L"DE.RmlUiBoxShadowSrv");
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
        srvDesc.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Texture2D.MipLevels     = 1;
        const D3D12_CPU_DESCRIPTOR_HANDLE cpuSrv = srvHeap->GetCPUDescriptorHandleForHeapStart();
        device->CreateShaderResourceView(copy.get(), &srvDesc, cpuSrv);
        Dark::DescriptorRingHeap* ring = m_renderer->descriptorRing();
        const uint32_t            ringOffset = ring ? ring->allocatePersistentLogged(1) : Dark::DescriptorRing::kInvalid;
        if (!ring || ringOffset == Dark::DescriptorRing::kInvalid)
        {
            Dark::forgetResource(copy.get());
            m_renderer->deferRelease(std::move(copy));
            m_renderer->deferRelease(srvHeap.Get());
            return 0;
        }
        ring->copySlots(ringOffset, &cpuSrv, 1);

        // The layer is bound as a render target. Unbind it before the copy barrier.
        m_cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        {
            Dark::EnhancedBarrierList barriers(m_cmd);
            barriers.transitionTo(layer.res.get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
            barriers.transitionTo(copy.get(), D3D12_RESOURCE_STATE_COPY_DEST);
        }
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource        = layer.res.get();
        src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = src;
        dst.pResource                   = copy.get();
        D3D12_BOX box{};
        box.left   = static_cast<UINT>(region.left);
        box.top    = static_cast<UINT>(region.top);
        box.front  = 0;
        box.right  = static_cast<UINT>(region.right);
        box.bottom = static_cast<UINT>(region.bottom);
        box.back   = 1;
        m_cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        {
            Dark::EnhancedBarrierList barriers(m_cmd);
            barriers.transitionTo(layer.res.get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
            barriers.transitionTo(copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        bindColorTarget();

        const Rml::TextureHandle handle = allocTex(0.0f);
        TexSlot&                 slot   = m_textures[static_cast<size_t>(handle - 1)];
        slot.copy       = std::move(copy);
        slot.srvHeap    = std::move(srvHeap);
        slot.ringOffset = ringOffset;
        if (!m_loggedShadow)
        {
            m_loggedShadow = true;
            DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi box shadow texture {}x{}", w, h);
        }
        return handle;
    }

    Rml::CompiledFilterHandle RmlRender::SaveLayerAsMaskImage()
    {
        if (!m_cmd || !m_psoFullMask || m_layerCount <= 0 || !ensureLayers())
        {
            if (!m_loggedMaskFail)
            {
                m_loggedMaskFail = true;
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi mask image failed");
            }
            return 0;
        }
        LayerTex& layer = m_layers[m_layerCount - 1];
        if (!layer.res || !m_mask.res)
            return 0;

        m_cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        {
            Dark::EnhancedBarrierList barriers(m_cmd);
            barriers.transitionTo(layer.res.get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
            barriers.transitionTo(m_mask.res.get(), D3D12_RESOURCE_STATE_COPY_DEST);
        }
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource        = layer.res.get();
        src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = src;
        dst.pResource                   = m_mask.res.get();
        D3D12_BOX box{};
        box.right  = m_layerW;
        box.bottom = m_layerH;
        box.back   = 1;
        m_cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        {
            Dark::EnhancedBarrierList barriers(m_cmd);
            barriers.transitionTo(layer.res.get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
            barriers.transitionTo(m_mask.res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        bindColorTarget();

        FilterSlot slot{};
        slot.live = true;
        slot.mask = true;
        for (size_t i = 0; i < m_filters.size(); ++i)
        {
            if (!m_filters[i].live)
            {
                m_filters[i] = slot;
                if (!m_loggedMask)
                {
                    m_loggedMask = true;
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi mask image {}x{}", m_layerW, m_layerH);
                }
                return static_cast<Rml::CompiledFilterHandle>(i + 1);
            }
        }
        m_filters.push_back(slot);
        if (!m_loggedMask)
        {
            m_loggedMask = true;
            DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi mask image {}x{}", m_layerW, m_layerH);
        }
        return static_cast<Rml::CompiledFilterHandle>(m_filters.size());
    }

    void RmlRender::bindLayerHandle(Rml::LayerHandle handle, bool withStencil)
    {
        if (!m_cmd || !m_renderer)
            return;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
        if (handle == 0)
            rtv = m_renderer->backBufferRtv();
        else if (LayerTex* layer = layerByHandle(handle))
        {
            toRenderTarget(*layer);
            rtv = layer->rtv;
        }
        if (rtv.ptr == 0)
            return;
        const bool stencil = withStencil && m_dsvCpu.ptr != 0;
        m_cmd->OMSetRenderTargets(1, &rtv, FALSE, stencil ? &m_dsvCpu : nullptr);
    }

    void RmlRender::bindLayerSlot(int slot, bool withStencil)
    {
        if (slot < 0 || slot >= kLayerSlots)
            return;
        bindLayerHandle(static_cast<Rml::LayerHandle>(slot + 1), withStencil);
    }

    void RmlRender::bindPost(int index)
    {
        if (!m_cmd || index < 0 || index > 1)
            return;
        toRenderTarget(m_post[index]);
        m_cmd->OMSetRenderTargets(1, &m_post[index].rtv, FALSE, nullptr);
    }

    void RmlRender::toRenderTarget(LayerTex& layer)
    {
        if (!m_cmd || !layer.res)
            return;
        Dark::EnhancedBarrierList barriers(m_cmd);
        barriers.transitionTo(layer.res.get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    }

    void RmlRender::toShaderResource(LayerTex& layer)
    {
        if (!m_cmd || !layer.res)
            return;
        Dark::EnhancedBarrierList barriers(m_cmd);
        barriers.transitionTo(layer.res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    bool RmlRender::copyBackBuffer()
    {
        if (!m_cmd || !m_renderer || !ensureLayers() || !m_backdrop.res)
            return false;
        ID3D12Resource* back = m_renderer->backBufferResource();
        if (!back)
            return false;
        const D3D12_RESOURCE_DESC backDesc = back->GetDesc();
        if (backDesc.Width < m_layerW || backDesc.Height < m_layerH)
            return false;

        m_cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        {
            Dark::EnhancedBarrierList barriers(m_cmd);
            barriers.transitionTo(back, D3D12_RESOURCE_STATE_COPY_SOURCE);
            barriers.transitionTo(m_backdrop.res.get(), D3D12_RESOURCE_STATE_COPY_DEST);
        }
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource        = back;
        src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = src;
        dst.pResource                   = m_backdrop.res.get();
        D3D12_BOX box{};
        box.right  = m_layerW;
        box.bottom = m_layerH;
        box.back   = 1;
        m_cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        {
            Dark::EnhancedBarrierList barriers(m_cmd);
            barriers.transitionTo(back, D3D12_RESOURCE_STATE_RENDER_TARGET);
            barriers.transitionTo(m_backdrop.res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        return true;
    }

    void RmlRender::drawFull(LayerTex& source, ID3D12PipelineState* pso, float opacity, float texelX, float texelY, const float weights[8],
        LayerTex* mask, const float* colorMatrix)
    {
        Dark::DescriptorRingHeap* ring = m_renderer ? m_renderer->descriptorRing() : nullptr;
        if (!m_cmd || !pso || !source.res || !m_layerSrvHeap || !m_root || !ring || source.srv.ptr == 0)
            return;
        toShaderResource(source);
        if (mask && mask->res)
            toShaderResource(*mask);
        float constants[32] = {};
        if (colorMatrix)
            std::memcpy(constants, colorMatrix, sizeof(float) * 16);
        constants[17] = opacity;
        constants[18]       = texelX;
        constants[19]       = texelY;
        const D3D12_RECT region = scissorRect();
        const float      width  = m_viewW > 0 ? static_cast<float>(m_viewW) : 1.0f;
        const float      height = m_viewH > 0 ? static_cast<float>(m_viewH) : 1.0f;
        constants[20]           = (static_cast<float>(region.left) + 0.5f) / width;
        constants[21]           = (static_cast<float>(region.top) + 0.5f) / height;
        constants[22]           = (static_cast<float>(region.right) - 0.5f) / width;
        constants[23]           = (static_cast<float>(region.bottom) - 0.5f) / height;
        if (constants[22] < constants[20])
            constants[22] = constants[20];
        if (constants[23] < constants[21])
            constants[23] = constants[21];
        std::memcpy(constants + 24, weights, sizeof(float) * 8);

        const D3D12_GPU_DESCRIPTOR_HANDLE sourceGpu = ring->frameTable(&source.srv, 1);
        if (sourceGpu.ptr == 0)
            return;
        D3D12_GPU_DESCRIPTOR_HANDLE maskGpu{};
        if (mask && mask->res)
        {
            if (mask->srv.ptr == 0)
                return;
            maskGpu = ring->frameTable(&mask->srv, 1);
            if (maskGpu.ptr == 0)
                return;
        }

        m_cmd->SetGraphicsRootSignature(m_root.Get());
        m_cmd->SetPipelineState(pso);
        m_cmd->SetGraphicsRootDescriptorTable(1, sourceGpu);
        if (mask && mask->res)
            m_cmd->SetGraphicsRootDescriptorTable(3, maskGpu);
        m_cmd->SetGraphicsRoot32BitConstants(0, 32, constants, 0);
        if (pso == m_psoFullCompositeClip.Get())
            m_cmd->OMSetStencilRef(m_stencilRef);
        m_cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_cmd->DrawInstanced(3, 1, 0, 0);
    }

    RmlRender::LayerTex* RmlRender::layerByHandle(Rml::LayerHandle handle)
    {
        if (handle == 0 || handle > static_cast<Rml::LayerHandle>(kLayerSlots))
            return nullptr;
        LayerTex& layer = m_layers[static_cast<size_t>(handle - 1)];
        if (!layer.res)
            return nullptr;
        return &layer;
    }

    bool RmlRender::ensureLayers()
    {
        if (!m_renderer || !m_renderer->device() || m_viewW <= 0 || m_viewH <= 0)
            return false;
        const UINT w = static_cast<UINT>(m_viewW);
        const UINT h = static_cast<UINT>(m_viewH);
        if (m_layers[0].res && m_backdrop.res && m_mask.res && m_layerW == w && m_layerH == h)
            return true;
        if (m_layerFailW == w && m_layerFailH == h)
            return false;

        ID3D12Device* device = m_renderer->device();
        if (!m_layerRtvHeap)
        {
            D3D12_DESCRIPTOR_HEAP_DESC rtvHeap{};
            rtvHeap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            rtvHeap.NumDescriptors = kLayerSlots + 4;
            D3D12_DESCRIPTOR_HEAP_DESC srvHeap = rtvHeap;
            srvHeap.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            srvHeap.Flags                      = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
            if (failedHr(device->CreateDescriptorHeap(&rtvHeap, IID_PPV_ARGS(&m_layerRtvHeap)), "RmlUi layer RTV heap")
                || failedHr(device->CreateDescriptorHeap(&srvHeap, IID_PPV_ARGS(&m_layerSrvHeap)), "RmlUi layer SRV heap"))
            {
                m_layerFailW = w;
                m_layerFailH = h;
                return false;
            }
            m_layerRtvHeap->SetName(L"DE.RmlUiLayerRtvHeap");
            m_layerSrvHeap->SetName(L"DE.RmlUiLayerSrvHeap");
            m_layerRtvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            m_layerSrvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }

        bool ok = true;
        for (int i = 0; i < kLayerSlots; ++i)
            ok = createLayerTex(device, m_layers[i], i, w, h) && ok;
        ok = createLayerTex(device, m_post[0], kLayerSlots, w, h) && ok;
        ok = createLayerTex(device, m_post[1], kLayerSlots + 1, w, h) && ok;
        ok = createLayerTex(device, m_backdrop, kLayerSlots + 2, w, h) && ok;
        ok = createLayerTex(device, m_mask, kLayerSlots + 3, w, h) && ok;
        if (m_backdrop.res)
            m_backdrop.res->SetName(L"DE.RmlUiBackdrop");
        if (m_mask.res)
            m_mask.res->SetName(L"DE.RmlUiMask");
        if (!ok)
        {
            m_layerFailW = w;
            m_layerFailH = h;
            return false;
        }
        m_layerW     = w;
        m_layerH     = h;
        m_layerFailW = 0;
        m_layerFailH = 0;
        DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi layer {}x{}", w, h);
        return true;
    }

    bool RmlRender::createLayerTex(ID3D12Device* device, LayerTex& layer, int slot, UINT w, UINT h)
    {
        if (layer.res)
        {
            Dark::forgetResource(layer.res.get());
            if (m_renderer)
                m_renderer->deferRelease(std::move(layer.res));
            layer.res.reset();
        }

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width            = w;
        desc.Height           = h;
        desc.DepthOrArraySize = 1;
        desc.MipLevels        = 1;
        desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;

        // Transparent black. PushLayer clears to the same color, which keeps warning #820 quiet.
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        wchar_t name[32] = {};
        swprintf_s(name, L"DE.RmlUiLayer%u", static_cast<unsigned>(slot));
        layer.res = Dark::GpuAllocator::createTextureFromDevice(device, desc, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear, name);
        if (!layer.res)
            return false;
        Dark::trackResource(layer.res.get(), D3D12_RESOURCE_STATE_RENDER_TARGET);

        D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_layerRtvHeap->GetCPUDescriptorHandleForHeapStart();
        D3D12_CPU_DESCRIPTOR_HANDLE srv = m_layerSrvHeap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(slot) * m_layerRtvStride;
        srv.ptr += static_cast<SIZE_T>(slot) * m_layerSrvStride;
        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format        = DXGI_FORMAT_R8G8B8A8_UNORM;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        device->CreateRenderTargetView(layer.res.get(), &rtvDesc, rtv);
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
        srvDesc.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Texture2D.MipLevels     = 1;
        device->CreateShaderResourceView(layer.res.get(), &srvDesc, srv);
        layer.rtv = rtv;
        layer.srv = srv;
        return true;
    }

    void RmlRender::releaseLayerTextures(Dark::Renderer& renderer)
    {
        for (LayerTex& layer : m_layers)
            releaseOneLayer(renderer, layer);
        for (LayerTex& layer : m_post)
            releaseOneLayer(renderer, layer);
        releaseOneLayer(renderer, m_backdrop);
        releaseOneLayer(renderer, m_mask);
        m_layerRtvHeap.Reset();
        m_layerSrvHeap.Reset();
        m_layerW     = 0;
        m_layerH     = 0;
        m_layerFailW = 0;
        m_layerFailH = 0;
        m_filters.clear();
    }

    void RmlRender::releaseOneLayer(Dark::Renderer& renderer, LayerTex& layer)
    {
        if (!layer.res)
            return;
        Dark::forgetResource(layer.res.get());
        renderer.deferRelease(std::move(layer.res));
        layer.res.reset();
        layer.rtv = {};
        layer.srv = {};
    }

    void RmlRender::clearStencil(UINT8 value)
    {
        if (!m_cmd || m_dsvCpu.ptr == 0)
            return;
        if (!m_scissorEnabled)
        {
            m_cmd->ClearDepthStencilView(m_dsvCpu, D3D12_CLEAR_FLAG_STENCIL, 1.0f, value, 0, nullptr);
            return;
        }
        const D3D12_RECT rect = scissorRect();
        m_cmd->ClearDepthStencilView(m_dsvCpu, D3D12_CLEAR_FLAG_STENCIL, 1.0f, value, 1, &rect);
    }

} // namespace RmlUiDetail
