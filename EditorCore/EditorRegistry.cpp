#include "EditorCore/EditorRegistry.h"

#include "Core/Log.h"

#include <cstring>

namespace Dark
{
    namespace
    {
        template <typename Desc> bool addUnique(std::vector<Desc>& list, const Desc& desc, const char* Desc::* key, const char* label)
        {
            const char* value = desc.*key;
            if (!value)
            {
                DE_LOG_WARN("EditorRegistry: null {}", label);
                return false;
            }

            for (const Desc& existing : list)
            {
                const char* existingKey = existing.*key;
                if (existingKey && std::strcmp(existingKey, value) == 0)
                {
                    DE_LOG_WARN("EditorRegistry: duplicate {} '{}'", label, value);
                    return false;
                }
            }

            list.push_back(desc);
            return true;
        }

    } // namespace

    bool EditorRegistry::addPanel(const EditorPanelDesc& desc)
    {
        return addUnique(m_panels, desc, &EditorPanelDesc::id, "panel id");
    }

    bool EditorRegistry::addInspector(const EditorInspectorDesc& desc)
    {
        return addUnique(m_inspectors, desc, &EditorInspectorDesc::typeName, "inspector typeName");
    }

    bool EditorRegistry::addAssetKind(const EditorAssetKindDesc& desc)
    {
        return addUnique(m_assetKinds, desc, &EditorAssetKindDesc::extension, "asset extension");
    }

    std::span<const EditorPanelDesc> EditorRegistry::panels() const
    {
        return m_panels;
    }

    std::span<const EditorInspectorDesc> EditorRegistry::inspectors() const
    {
        return m_inspectors;
    }

    std::span<const EditorAssetKindDesc> EditorRegistry::assetKinds() const
    {
        return m_assetKinds;
    }

} // namespace Dark
