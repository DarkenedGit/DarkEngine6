#pragma once

#include "Game/CamouflageCopyRect.h"
#include "Game/CamouflagePipeline.h"
#include "Render/SceneRenderer.h"

#include <d3d12.h>

namespace Dark
{
    class Renderer;

    // The camouflaged body in the game slot (SceneRenderer::addGameFeature): an HDR copy, then the
    // body, which samples the copy and writes depth.
    class CamouflageFeature final : public IGameFeature
    {
    public:
        // The host's body draw, `fn(ctx, pass, sceneTable, draws)`, with HDR and writable depth bound;
        // `sceneTable` holds the HDR copy (CamouflagePipeline::drawModel). Held by reference: the
        // callable must outlive execute().
        struct Draw
        {
            void* ctx                                                                                                           = nullptr;
            void (*fn)(void* ctx, Rg::PassContext& pass, D3D12_GPU_DESCRIPTOR_HANDLE sceneTable, const WorldDrawContext& draws) = nullptr;

            template <class F> static Draw of(F& f)
            {
                return { const_cast<void*>(static_cast<const void*>(&f)),
                         [](void* c, Rg::PassContext& pass, D3D12_GPU_DESCRIPTOR_HANDLE sceneTable, const WorldDrawContext& draws) { (*static_cast<F*>(c))(pass, sceneTable, draws); } };
            }
            void operator()(Rg::PassContext& pass, D3D12_GPU_DESCRIPTOR_HANDLE sceneTable, const WorldDrawContext& draws) const
            {
                fn(ctx, pass, sceneTable, draws);
            }
        };

        // False (logged as an error with `tag`) when the pipeline cannot be created; camouflage is
        // then disabled.
        bool create(Renderer& renderer, const char* tag);
        void release();

        bool isValid() const
        {
            return m_pipeline.isValid();
        }
        CamouflagePipeline& pipeline()
        {
            return m_pipeline;
        }

        // This frame's body draw; empty (camouflage off) adds no passes. Only the next addPasses
        // uses it, so set it every frame.
        void setFrameDraw(const Draw& draw)
        {
            m_draw = draw;
        }

        // This frame's HDR copy region, from camouflageCopyRect on the same bodies the draw uses.
        // Full (the default) copies the whole target when the bounds cannot be computed. Empty
        // skips the copy. Only the next addPasses uses it, so set it every frame with the draw.
        // Clears a pending setFrameCopyBodies for this frame.
        void setFrameCopyRect(const CamouflageCopyRect& rect)
        {
            m_copyRect      = rect;
            m_copyDeferred  = false;
            m_copyBodies    = nullptr;
            m_copyBodyCount = 0;
            m_copyViewProj  = nullptr;
            m_copyWidth     = 0;
            m_copyHeight    = 0;
            m_copySkinned   = false;
        }

        // Bodies and viewProj must outlive execute(). The copy pass reads *viewProj when it
        // records, after the G-buffer has written this frame's camera. A skinned body whose
        // pose may leave the inflated bind AABB is Full. count 0 is Empty.
        void setFrameCopyBodies(const CamouflageBodyBounds* bodies, uint32_t count, const Math::Matrix4f* viewProj, uint32_t viewportWidth, uint32_t viewportHeight, bool skinned = false)
        {
            m_copyDeferred  = true;
            m_copyBodies    = bodies;
            m_copyBodyCount = count;
            m_copyViewProj  = viewProj;
            m_copyWidth     = viewportWidth;
            m_copyHeight    = viewportHeight;
            m_copySkinned   = skinned;
            m_copyRect      = CamouflageCopyRect{ CamouflageCopyKind::Empty };
        }

        void addPasses(FeatureBuilder& b, Renderer& renderer, const WorldDrawContext& draws) override;

    private:
        CamouflagePipeline          m_pipeline;
        Draw                        m_draw;
        CamouflageCopyRect          m_copyRect{ CamouflageCopyKind::Full };
        bool                        m_copyDeferred  = false;
        const CamouflageBodyBounds* m_copyBodies    = nullptr;
        uint32_t                    m_copyBodyCount = 0;
        const Math::Matrix4f*       m_copyViewProj  = nullptr;
        uint32_t                    m_copyWidth     = 0;
        uint32_t                    m_copyHeight    = 0;
        bool                        m_copySkinned   = false;
    };

} // namespace Dark
