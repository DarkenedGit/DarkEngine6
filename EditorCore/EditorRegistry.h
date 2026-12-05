#pragma once

#include "ECS/Entity.h"
#include "ECS/World.h"

#include <span>
#include <vector>

namespace Dark
{

    struct EditorContext
    {
        World* world = nullptr;
        Entity selected{};
        bool   playing = false;
    };

    struct EditorPanelDesc
    {
        const char* id                               = nullptr;
        const char* menu                             = nullptr;
        bool*       open                             = nullptr;
        void (*draw)(EditorContext& ctx, void* user) = nullptr;
        void* user                                   = nullptr;
    };

    struct EditorInspectorDesc
    {
        const char* typeName                                        = nullptr;
        void (*draw)(EditorContext& ctx, Entity entity, void* user) = nullptr;
        void* user                                                  = nullptr;
    };

    struct EditorAssetKindDesc
    {
        const char* extension                                                 = nullptr;
        void (*open)(EditorContext& ctx, const char* virtualPath, void* user) = nullptr;
        void* user                                                            = nullptr;
    };

    class EditorRegistry
    {
    public:
        bool addPanel(const EditorPanelDesc& desc);
        bool addInspector(const EditorInspectorDesc& desc);
        bool addAssetKind(const EditorAssetKindDesc& desc);

        // Pointers into these spans are invalidated by a successful add of that kind.
        std::span<const EditorPanelDesc>     panels() const;
        std::span<const EditorInspectorDesc> inspectors() const;
        std::span<const EditorAssetKindDesc> assetKinds() const;

    private:
        std::vector<EditorPanelDesc>     m_panels;
        std::vector<EditorInspectorDesc> m_inspectors;
        std::vector<EditorAssetKindDesc> m_assetKinds;
    };

} // namespace Dark
