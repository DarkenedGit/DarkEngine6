#include "EditorApp.h"

#include "Editor/EditorInternals.h"
#include "Editor/EditorObject.h"
#include "Scene/SceneFile.h"
#include "Core/Log.h"
#include "Core/UiPalette.h"
#include "Math/Vector3f.h"
#include "Render/ModelDraw.h"
#include "Assets/Model.h"
#include "Animation/AnimGraphTick.h"

#include <imgui.h>

#include <cmath>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace Dark;
using namespace Dark::EditorDetail;
using namespace Math;

EditorApp::EditorApp(const AppConfig& cfg)
    : Application(cfg)
    , m_cliJoin(cfg.netJoin.ipv4 != 0 || cfg.netJoin.port != 0)
{
    m_sceneWorld.terrainSeaLevel = 32.0f;
}

EditorApp::~EditorApp()
{
    cancelFoliageSpawn();
}

float EditorApp::snap(float v, float grid)
{
    if (grid <= 0.0f)
        return v;
    return std::floor(v / grid + 0.5f) * grid;
}

void EditorApp::loadTypeIcons()
{
    if (!m_imgui.isReady())
        return;

    int loaded = 0;
    m_archetypeIcons.clear();
    for (const Archetype& archetype : archetypes())
    {
        const auto colon = archetype.name.rfind(':');
        const std::string bare = (colon == std::string::npos) ? archetype.name : archetype.name.substr(colon + 1);
        const std::string virt = "ui/icons/" + bare + ".png";
        const std::filesystem::path path = assets().resolve(virt);
        ArchetypeIcon slot;
        slot.key = archetype.name;
        if (path.empty() || !slot.texture.createFromFile(renderer(), path, Dark::Color::TextureUsage::Hud))
        {
            DE_LOG_WARN("EditorApp: missing UI icon '{}'", virt);
            continue;
        }
        slot.id = m_imgui.addTexture(renderer(), slot.texture);
        if (slot.id != 0)
            ++loaded;
        m_archetypeIcons.push_back(std::move(slot));
    }

    auto loadNamed = [&](const char* virt, Dark::Texture2D& tex, uint64_t& id) {
        const std::filesystem::path path = assets().resolve(virt);
        if (path.empty() || !tex.createFromFile(renderer(), path, Dark::Color::TextureUsage::Hud))
        {
            DE_LOG_WARN("EditorApp: missing UI icon '{}'", virt);
            return;
        }
        id = m_imgui.addTexture(renderer(), tex);
        if (id != 0)
            ++loaded;
    };
    loadNamed("ui/icons/file.png", m_fileIcon, m_fileIconId);
    loadNamed("ui/icons/folder.png", m_folderIcon, m_folderIconId);
    DE_LOG_INFO("EditorApp: {} UI icons loaded", loaded);
}

uint64_t EditorApp::archetypeIconId(std::string_view archetypeId) const
{
    for (const ArchetypeIcon& slot : m_archetypeIcons)
    {
        if (slot.key == archetypeId)
            return slot.id;
    }
    return 0;
}

void EditorApp::applySceneMode(SceneMode mode)
{
    if (mode != SceneMode::Scene3D)
        return;
    m_sceneMode = SceneMode::Scene3D;
    renderer().setClearColor(UiPalette::kVoid.r, UiPalette::kVoid.g, UiPalette::kVoid.b, 1.0f);
    m_placeArchetype = "core:cube";
    applyIbl();
}

void EditorApp::newScene3D()
{
    if (netSceneLocked())
        return;
    invalidatePendingSceneLoad();
    m_sceneWorld.ibl = IblSettings{};
    applySceneMode(SceneMode::Scene3D);
    m_scenePath.clear();
    m_sceneName = "untitled";
    m_save.setWorldIdentity(std::filesystem::path(), "", "");
    clearScene();
    removeEditorTerrain();
    releaseUnreferencedAssets();
    m_authoredWater = {};
    m_authoredExposure = {};
    m_sceneWorld.stealth = {};
    m_authoredGrass = {};
    m_sceneWorld.wind          = Terrain::defaultWindSettings();
    applyAuthoredGrass();
    applyAuthoredStealth();
    m_sceneWorld.env = Sky::Environment{};
    ensureGlobalLights();
    m_sceneWorld.env.evaluate();
    applySkyToLights();
    m_camera.LookAt(Vector3f(8.0f, 6.0f, -10.0f), Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f));
    DE_LOG_INFO("Editor: new 3D scene");
    resetFoliageAuthoring();
}

const Mesh* EditorApp::meshForObject(const SceneObjectData& object, bool netStandIn) const
{
    const char* kind = editorPrimitiveKind(object);
    if (!kind && netStandIn)
        kind = "cube";
    if (!kind)
        return nullptr;
    if (kind == std::string_view("sphere"))
        return m_sphereMesh.valid() ? &m_sphereMesh : &m_cubeMesh;
    return &m_cubeMesh;
}
