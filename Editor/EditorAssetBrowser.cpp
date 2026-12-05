#include "EditorApp.h"

#include "Core/Log.h"
#include "Math/Ray3f.h"
#include "Math/Vector2f.h"

#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace Dark;
using namespace Math;

namespace
{
    void collectAssetPlaceable(void*, const char* modeName, std::vector<AssetPlaceRow>& out)
    {
        out.clear();
        const std::string_view mode = modeName ? std::string_view(modeName) : std::string_view{};
        for (const Archetype& archetype : archetypes())
        {
            if (!archetypeVisibleInMode(archetype, mode))
                continue;
            AssetPlaceRow row;
            row.hotkey = archetype.editor.hotkey;
            row.name   = archetype.name;
            row.label  = archetype.editor.label.empty() ? archetype.name : archetype.editor.label;
            row.icon   = archetype.editor.icon;
            out.push_back(std::move(row));
        }
    }
} // namespace

std::string EditorApp::archetypeForModelPath(std::string_view virt)
{
    const size_t slash = virt.find_last_of("/\\");
    const std::string_view file = (slash == std::string_view::npos) ? virt : virt.substr(slash + 1);
    const size_t dot = file.find_last_of('.');
    const std::string_view stem = (dot == std::string_view::npos) ? file : file.substr(0, dot);
    const Archetype* match = archetypeMatchingModelStem(stem);
    if (!match || match->name.empty())
        return "core:model";
    bool character = false;
    bool solid = false;
    for (const ArchetypeBehavior& behavior : match->behaviors)
    {
        if (behavior.name == "player.controller" || behavior.name.starts_with("ai."))
            character = true;
        if (behavior.name == "prop.solid")
            solid = true;
    }
    if (character || !solid)
        return match->name;
    return "core:model";
}

void EditorApp::queueAssetPlace(void* user, const char* archetypeId, const char* modelPath, bool useMouse)
{
    EditorApp* app = static_cast<EditorApp*>(user);
    const std::string_view id = archetypeId ? std::string_view(archetypeId) : std::string_view{};
    app->m_queueAssetPlace = true;
    app->m_queueAssetArchetype = id.empty() ? std::string("core:cube") : std::string(id);
    app->m_queueAssetModel[0] = 0;
    if (modelPath && modelPath[0])
        strncpy_s(app->m_queueAssetModel, modelPath, _TRUNCATE);
    app->m_queueAssetUseMouse = useMouse;
    if (useMouse)
    {
        app->m_queueAssetMouseX = app->input().mouseX();
        app->m_queueAssetMouseY = app->input().mouseY();
    }
}

void EditorApp::flushQueuedAssetPlace()
{
    SceneObjectData authored{};
    std::string id = m_queueAssetArchetype.empty() ? std::string("core:cube") : m_queueAssetArchetype;
    if (m_queueAssetModel[0])
    {
        sceneWriteModelPath(authored, m_queueAssetModel);
        id = archetypeForModelPath(m_queueAssetModel);
    }

    if (m_sceneMode == SceneMode::Scene2D)
    {
        SceneObjectData probe{};
        probe.archetype = id;
        if (!editorShownInMode(probe, "2d"))
        {
            DE_LOG_WARN("Editor: cannot place '{}' in a 2D scene", id);
            return;
        }
        Vector2f p{};
        if (m_queueAssetUseMouse)
        {
            p = m_camera2D.ScreenToWorld(
                Vector2f(static_cast<float>(m_queueAssetMouseX), static_cast<float>(m_queueAssetMouseY)),
                static_cast<float>(renderer().width()),
                static_cast<float>(renderer().height()));
        }
        else
            worldFromMouse2D(p);
        if (m_gridSnap > 0.0f)
        {
            p.x = snap(p.x, m_gridSnap);
            p.y = snap(p.y, m_gridSnap);
        }
        float col[4]{ 1.0f, 1.0f, 1.0f, 1.0f };
        editorDefaultColor(id, col);
        Vector3f scale{ 1.0f, 1.0f, 1.0f };
        editorDefaultScale(id, scale);
        const Entity e = spawnObject(id, Vector3f(p.x, p.y, 0.0f), scale, Quaternion::IDENTITY, col, nullptr);
        if (e.valid())
            audio().play3D(m_sfxPlace, Vector3f(p.x, p.y, 0.0f), 0.65f);
        return;
    }

    Vector3f hit{};
    bool     ok = false;
    if (m_queueAssetUseMouse)
    {
        const Ray3f ray = m_camera.ScreenPointToRay(
            static_cast<float>(m_queueAssetMouseX),
            static_cast<float>(m_queueAssetMouseY),
            static_cast<float>(renderer().width()),
            static_cast<float>(renderer().height()));
        ok = groundHitFromRay(ray, hit);
    }
    if (!ok)
    {
        const Ray3f ray(m_camera.GetPosition(), m_camera.GetLook());
        ok = groundHitFromRay(ray, hit);
    }
    if (!ok)
    {
        DE_LOG_WARN("Editor: asset place failed (no ground hit)");
        return;
    }
    const SceneObjectData* authoredPtr = sceneModelPath(authored).empty() ? nullptr : &authored;
    placeAtWorld(id, hit, authoredPtr);
}

uint64_t EditorApp::iconForArchetype(void* user, const char* archetypeId)
{
    return static_cast<const EditorApp*>(user)->archetypeIconId(archetypeId ? archetypeId : "");
}

void EditorApp::refreshAssetListing()
{
    Dark::refreshAssetListing(m_assetListing);
}

void EditorApp::drawAssetDropTarget()
{
    Dark::drawAssetDropTarget(&EditorApp::queueAssetPlace, this);
}

void EditorApp::drawAssetBrowser()
{
    const char* modeName = (m_sceneMode == SceneMode::Scene2D) ? "2d" : "3d";
    Dark::drawAssetBrowser(m_assetListing, &m_showAssetBrowser, !netClientLocked() && !m_playMode, modeName, m_folderIconId,
                           m_fileIconId, &EditorApp::queueAssetPlace, this, &EditorApp::iconForArchetype, &collectAssetPlaceable);
}
