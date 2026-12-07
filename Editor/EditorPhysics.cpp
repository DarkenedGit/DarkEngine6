#include "EditorApp.h"

#include "Play/PhysicsGround.h"
#include "Play/PlayBody.h"

#include "Assets/Model.h"
#include "Character/PlayerMotorComponent.h"
#include "Core/Json.h"
#include "Core/Log.h"
#include "ContentDb/SceneObjectSpawn.h"
#include "ECS/Components.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsFile.h"
#include "Physics/PhysicsLimits.h"
#include "Scene/EntityMaster.h"
#include "Scene/SceneTypes.h"
#include "Core/ContentRoots.h"
#include "Core/PathText.h"
#include "EditorUi/EditorFileDialog.h"

#include "Ui/ImGuiWidgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace Dark::Math;

namespace
{
    bool scaleNear(const Dark::Math::Vector3f& a, const Dark::Math::Vector3f& b)
    {
        return std::fabs(a.x - b.x) < 1.0e-4f && std::fabs(a.y - b.y) < 1.0e-4f && std::fabs(a.z - b.z) < 1.0e-4f;
    }

    float estimatedMass(const Dark::PhysicsComponent& phys, const Dark::Math::Vector3f& scale)
    {
        if (phys.shape == Dark::PhysicsShapeKind::Box)
            return phys.density * std::fabs(scale.x * scale.y * scale.z);
        if (phys.shape == Dark::PhysicsShapeKind::Sphere)
        {
            const float r = 0.5f * std::max(std::fabs(scale.x), std::max(std::fabs(scale.y), std::fabs(scale.z)));
            return phys.density * (4.0f / 3.0f * 3.14159265f * r * r * r);
        }
        return 0.0f;
    }
}

void EditorApp::ensurePhysicsWorld()
{
    if (m_sceneWorld.physics.valid())
        return;

    Physics::PhysicsWorldDesc desc;
    desc.enabled = true;
    desc.gravity = 24.0f;
    if (!m_sceneWorld.physics.create(desc))
    {
        DE_LOG_ERROR(LogCategory::Collision, "Editor: physics world create failed");
        return;
    }
    m_surfaces.loadFromContent();
    m_sceneWorld.physics.setSurfaceCatalog(&m_surfaces);
    rebuildPhysicsGround();
}

// Physics ground = the terrain's coarse height map as a Box3D height field, plus one per
// resident fine tile (synced in simulatePhysics).
// No terrain (or height field failed) → flat stand-in box with its top at Y = 0.
// Called when the world is created and again on Play, so a loaded heightfield is picked up.
void EditorApp::rebuildPhysicsGround()
{
    if (!m_sceneWorld.physics.valid())
        return;

    if (m_sceneWorld.physicsGround != Physics::kNullPhysicsBody && m_sceneWorld.physicsGround != m_sceneWorld.terrainCollision.coarseBody())
        m_sceneWorld.physics.destroyBody(m_sceneWorld.physicsGround);
    m_sceneWorld.terrainCollision.clear(m_sceneWorld.physics);
    m_sceneWorld.physicsGround = Physics::kNullPhysicsBody;

    const Terrain::HeightMap& coarse = m_sceneWorld.terrain.coarse();
    if (m_haveTerrain && coarse.valid())
    {
        m_sceneWorld.physicsGround = Dark::bindTerrainGround(m_sceneWorld.physics, m_sceneWorld.terrainCollision, coarse, "Editor");
        if (m_sceneWorld.physicsGround != Physics::kNullPhysicsBody)
            return;
        DE_LOG_WARN(LogCategory::Collision, "Editor: terrain height field failed; using flat ground");
    }

    Physics::PhysicsBoxDesc ground;
    ground.position    = Vector3f(0.0f, -1.0f, 0.0f);
    ground.halfExtents = Vector3f(2000.0f, 1.0f, 2000.0f);
    ground.dynamic     = false;
    ground.friction    = 0.8f;
    m_sceneWorld.physicsGround    = m_sceneWorld.physics.createBox(ground);
    if (m_sceneWorld.physicsGround == Physics::kNullPhysicsBody)
        DE_LOG_WARN(LogCategory::Collision, "Editor: physics ground plane failed");
}

float EditorApp::playGroundHeight(float x, float z) const
{
    return Dark::raisedGroundY(m_sceneWorld.physics, m_sceneWorld.groundIgnore, m_sceneWorld.physicsGround, m_sceneWorld.terrain.heightAtWorld(x, z), x, z, m_playGroundProbeY);
}

void EditorApp::ensurePlayPhysicsVolumes()
{
    if (!m_playMode || !m_playPlayer.valid())
        return;
    ensurePhysicsWorld();
    if (!m_sceneWorld.physics.valid())
        return;

    world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent& so) {
        const bool player = e.id() == m_playPlayer.id();
        const std::string solidPrimitive = so.netStandIn ? std::string(editorNetReplicaPrimitive(so.source))
                                                         : sceneMeshPrimitive(so.source);
        const bool solid  = (so.netStandIn || sceneHasBehavior(so.source, "prop.solid"))
            && (solidPrimitive == "cube" || solidPrimitive == "sphere");
        if (!player && !solid)
            return;
        if (const PhysicsComponent* existing = world().get<PhysicsComponent>(e))
        {
            if (existing->enabled && !m_sceneWorld.physics.isBound(e))
                rebuildPhysicsBody(e);
            return;
        }

        PhysicsComponent phys;
        phys.enabled      = true;
        phys.density      = 1.0f;
        phys.friction     = 0.6f;
        phys.gravityScale = 1.0f;
        if (player)
        {
            phys.mode          = PhysicsBodyMode::Kinematic;
            phys.shape         = PhysicsShapeKind::Capsule;
            phys.fixedRotation = true;
        }
        else if (solidPrimitive == "sphere")
        {
            phys.mode  = PhysicsBodyMode::Static;
            phys.shape = PhysicsShapeKind::Sphere;
        }
        else
        {
            phys.mode  = PhysicsBodyMode::Static;
            phys.shape = PhysicsShapeKind::Box;
        }
        world().emplace<PhysicsComponent>(e, phys);
        rebuildPhysicsBody(e);
    });
}

void EditorApp::releasePhysicsBody(Entity e)
{
    if (m_sceneWorld.physics.valid())
        m_sceneWorld.physics.destroyBody(world(), e);
}

const Model* EditorApp::modelForPhysics(Entity e, AssetRef<Model>& held)
{
    held.reset();
    const ModelComponent* mc = world().get<ModelComponent>(e);
    if (!mc || mc->modelAssetID == NULL_ASSET)
        return nullptr;
    held = assets().getAs<Model>(mc->modelAssetID);
    return held.get();
}

void EditorApp::rebuildPhysicsBody(Entity e)
{
    ensurePhysicsWorld();
    if (!m_sceneWorld.physics.valid() || !world().alive(e))
        return;
    AssetRef<Model> held;
    const Model*    model = modelForPhysics(e, held);
    if (!Physics::bindPhysicsEntity(m_sceneWorld.physics, world(), e, model, &m_surfaces))
        DE_LOG_WARN(LogCategory::Collision, "Editor: physics bind failed for #{}", e.id());
}

namespace
{
    bool physicsFileKey(std::string_view key)
    {
        return key.find('/') != std::string_view::npos || key.find('\\') != std::string_view::npos || key.ends_with(".json");
    }

    std::string entityTypeKey(const EditorObjectComponent* so, const Model* model)
    {
        if (so)
        {
            const nlohmann::json parsed = nlohmann::json::parse(sceneMergedComponent(so->source, "Physics"), nullptr, false);
            std::string file;
            if (!parsed.is_discarded() && parsed.is_object())
                jsonStringOr(parsed, "file", file, std::string(), "Editor");
            if (!file.empty())
                return file;
        }
        if (model && !model->sourcePath().empty())
            return pathUtf8(model->sourcePath().stem());
        return {};
    }

} // namespace

void EditorApp::tryLoadModelPhysics(Entity e)
{
    if (!world().alive(e) || world().has<PhysicsComponent>(e))
        return;
    AssetRef<Model> held;
    const Model*    model = modelForPhysics(e, held);
    const EditorObjectComponent* so = findObject(e);
    const std::string typeKey = entityTypeKey(so, model);
    PhysicsComponent loaded;
    bool             loadedFile = false;
    if (physicsFileKey(typeKey))
    {
        const std::filesystem::path file = resolveContentFile(typeKey);
        loadedFile = !file.empty() && Physics::loadPhysicsSettingsFile(file, loaded);
    }
    else if (!typeKey.empty())
    {
        const EntityMaster master = loadEntityMasterType(typeKey);
        if (!master.physics.empty())
        {
            const std::filesystem::path file = resolveContentFile(master.physics);
            loadedFile = !file.empty() && Physics::loadPhysicsSettingsFile(file, loaded);
        }
    }
    if (!loadedFile && model && !model->sourcePath().empty())
        loadedFile = Physics::loadPhysicsSettingsForModel(model->sourcePath(), loaded);
    if (!loadedFile)
        return;
    world().emplace<PhysicsComponent>(e, std::move(loaded));
    rebuildPhysicsBody(e);
    DE_LOG_INFO(LogCategory::Collision, "Editor: loaded physics for '{}'", typeKey.empty() ? pathUtf8(model->sourcePath().filename()) : typeKey);
}

std::filesystem::path EditorApp::physicsFileSuggestion(Entity e)
{
    AssetRef<Model> held;
    const Model*    model = modelForPhysics(e, held);
    const EditorObjectComponent* so = findObject(e);
    const std::string typeKey = entityTypeKey(so, model);
    if (physicsFileKey(typeKey))
        return authoringContentFile(typeKey);
    if (!typeKey.empty())
    {
        const EntityMaster master = loadEntityMasterType(typeKey);
        if (!master.physics.empty())
            return authoringContentFile(master.physics);
    }
    if (model && !model->sourcePath().empty())
        return Physics::physicsSidecarAuthoringPath(model->sourcePath());
    const std::filesystem::path root = authoringContentRoot();
    if (root.empty())
        return std::filesystem::path("object.physics.json");
    return root / "physics" / "object.physics.json";
}

bool EditorApp::savePhysicsWithDialog(Entity e)
{
    const PhysicsComponent* phys = world().get<PhysicsComponent>(e);
    if (!phys)
        return false;
    std::filesystem::path chosen;
    if (!pickEditorFile(window().nativeHandle(), true, L"Save Physics", L"Physics (*.physics.json;*.json)\0*.physics.json;*.json\0All files (*.*)\0*.*\0",
                        L"json", physicsFileSuggestion(e), chosen))
        return false;
    if (!Physics::savePhysicsSettingsFile(chosen, *phys))
        return false;
    if (m_sfxSave)
        audio().play2D(m_sfxSave, 0.45f);
    DE_LOG_INFO(LogCategory::Collision, "Editor: saved physics '{}'", pathUtf8(chosen));
    return true;
}

bool EditorApp::loadPhysicsWithDialog(Entity e)
{
    if (!world().alive(e) || !world().get<PhysicsComponent>(e))
        return false;
    std::filesystem::path chosen;
    if (!pickEditorFile(window().nativeHandle(), false, L"Load Physics", L"Physics (*.physics.json;*.json)\0*.physics.json;*.json\0All files (*.*)\0*.*\0",
                        L"json", physicsFileSuggestion(e), chosen))
        return false;
    PhysicsComponent loaded;
    if (!Physics::loadPhysicsSettingsFile(chosen, loaded))
    {
        DE_LOG_WARN(LogCategory::Collision, "Editor: could not load physics '{}'", pathUtf8(chosen));
        return false;
    }
    world().emplace<PhysicsComponent>(e, std::move(loaded));
    rebuildPhysicsBody(e);
    DE_LOG_INFO(LogCategory::Collision, "Editor: loaded physics '{}'", pathUtf8(chosen));
    return true;
}

bool EditorApp::savePhysicsForEntity(Entity e)
{
    return savePhysicsWithDialog(e);
}

PhysicsComponent EditorApp::defaultPhysicsFor(Entity e)
{
    PhysicsComponent phys;
    phys.enabled        = true;
    phys.density        = 1.0f;
    phys.friction       = 0.6f;
    phys.angularDamping = 0.05f;
    phys.gravityScale   = 1.0f;
    const EditorObjectComponent* so = findObject(e);
    if (so && sceneMeshPrimitive(so->source) == "sphere")
    {
        phys.shape = PhysicsShapeKind::Sphere;
        phys.mode  = PhysicsBodyMode::Dynamic;
    }
    else if (so && editorPawn(so->source))
    {
        phys.shape         = PhysicsShapeKind::Capsule;
        phys.mode          = PhysicsBodyMode::Kinematic;
        phys.fixedRotation = true;
    }
    else if (world().has<ModelComponent>(e))
    {
        phys.shape = PhysicsShapeKind::Model;
        phys.mode  = PhysicsBodyMode::Dynamic;
    }
    else
    {
        phys.shape = PhysicsShapeKind::Box;
        phys.mode  = PhysicsBodyMode::Dynamic;
    }
    return phys;
}

void EditorApp::syncEditPhysics()
{
    if (!m_sceneWorld.physics.valid() || m_playMode)
        return;
    m_sceneWorld.physics.step(0.0f, world());
    world().each<PhysicsComponent>([&](Entity e, PhysicsComponent& phys) {
        if (!phys.enabled)
        {
            if (m_sceneWorld.physics.isBound(e))
                m_sceneWorld.physics.destroyBody(world(), e);
            return;
        }
        const TransformComponent*   xf   = world().get<TransformComponent>(e);
        const PhysicsBodyComponent* body = world().get<PhysicsBodyComponent>(e);
        const bool                  scaleChanged = xf && body && body->valid && !scaleNear(body->bakedScale, xf->scale);
        if (!m_sceneWorld.physics.isBound(e) || !body || !body->valid || scaleChanged)
            rebuildPhysicsBody(e);
    });
    m_sceneWorld.physics.pushPoses(world(), true);
}

void EditorApp::simulatePhysics(float dt)
{
    if (!m_sceneWorld.physics.valid())
        return;
    Dark::syncTerrainGround(m_sceneWorld.physics, m_sceneWorld.terrainCollision, m_sceneWorld.terrain);

    // Play drives the possessed body to the motor pose. Edit mode has no player to hold.
    const bool holdPlayer = m_playMode && m_playPlayer.valid() && world().get<TransformComponent>(m_playPlayer) != nullptr;
    if (holdPlayer)
    {
        stepPossessedBody(m_sceneWorld.physics, world(), m_playPlayer, dt);
        return;
    }
    m_sceneWorld.physics.pushPoses(world(), false, {}, dt);
    m_sceneWorld.physics.step(dt, world());
    m_sceneWorld.physics.writeDynamicPoses(world());
}

void EditorApp::drawPhysicsInspector(Entity e)
{
    if (!e.valid() || !world().alive(e) || !world().get<TransformComponent>(e))
        return;
    const EditorObjectComponent* so       = findObject(e);
    const bool                   hasModel = world().has<ModelComponent>(e);
    const bool solid = so && (sceneHasBehavior(so->source, "prop.solid") || sceneHasComponent(so->source, "Model") || editorPawn(so->source));
    if (!hasModel && !solid)
        return;

    ImGui::Separator();
    ImGui::TextUnformatted("Physics");

    AssetRef<Model> held;
    const Model*    model = modelForPhysics(e, held);
    const std::filesystem::path sidecar = (model && !model->sourcePath().empty()) ? Physics::physicsSidecarAuthoringPath(model->sourcePath())
                                                                                    : std::filesystem::path{};
    if (!sidecar.empty())
        ImGui::TextWrapped("%s", pathUtf8(sidecar).c_str());
    else
        ImGui::TextDisabled("Cubes and spheres keep physics until the scene closes. A model can save a .physics.json.");

    const bool locked = netClientLocked();
    ImGui::BeginDisabled(locked);

    PhysicsComponent* phys = world().get<PhysicsComponent>(e);
    if (!phys)
    {
        if (ImGui::Button("Add Physics"))
        {
            world().emplace<PhysicsComponent>(e, defaultPhysicsFor(e));
            rebuildPhysicsBody(e);
        }
        ImGui::EndDisabled();
        ImGui::TextDisabled("Dynamic bodies fall during Play onto the Y = 0 ground.");
        return;
    }

    bool changed = false;
    changed |= Dark::PropCheckbox("Enabled", &phys->enabled);

    int body = 0;
    if (phys->mode == PhysicsBodyMode::Dynamic)
        body = 2;
    else if (phys->mode == PhysicsBodyMode::Kinematic || phys->mode == PhysicsBodyMode::Mover)
        body = 1;
    const char* bodies[] = { "Static", "Kinematic", "Dynamic" };
    if (Dark::PropCombo("Body", &body, bodies, 3))
    {
        phys->mode = body == 2 ? PhysicsBodyMode::Dynamic : (body == 1 ? PhysicsBodyMode::Kinematic : PhysicsBodyMode::Static);
        changed    = true;
    }

    int shape = static_cast<int>(phys->shape);
    if (shape < 0 || shape > 3)
        shape = 0;
    const char* shapes[] = { "Box", "Sphere", "Capsule", "Model" };
    if (Dark::PropCombo("Shape", &shape, shapes, 4))
    {
        phys->shape = static_cast<PhysicsShapeKind>(shape);
        changed     = true;
    }
    if (phys->shape == PhysicsShapeKind::Model)
        ImGui::TextDisabled("Model uses _col parts or a .collision.json. Otherwise a box from the mesh bounds.");
    if (phys->shape == PhysicsShapeKind::Capsule)
        ImGui::TextDisabled("Capsule follows the model bounds, or is 1.8 m tall with its feet at the origin when there is no model.");

    changed |= Dark::PropFloat("Density", &phys->density, 0.01f, Physics::kMinDensity, Physics::kMaxDensity, "%.3f");
    if (const TransformComponent* xf = world().get<TransformComponent>(e))
    {
        const float mass = estimatedMass(*phys, xf->scale);
        if (mass > 0.0f)
            ImGui::Text("Mass  %.2f", static_cast<double>(mass));
    }
    changed |= Dark::PropFloat("Friction", &phys->friction, 0.01f, 0.0f, Physics::kMaxFriction, "%.3f");
    changed |= Dark::PropFloat("Restitution", &phys->restitution, 0.01f, 0.0f, 1.0f, "%.3f");
    changed |= Dark::PropFloat("Linear damping", &phys->linearDamping, 0.01f, 0.0f, Physics::kMaxDamping, "%.3f");
    changed |= Dark::PropFloat("Angular damping", &phys->angularDamping, 0.01f, 0.0f, Physics::kMaxDamping, "%.3f");
    changed |= Dark::PropFloat("Gravity scale", &phys->gravityScale, 0.01f, Physics::kMinGravityScale, Physics::kMaxGravityScale, "%.2f");
    changed |= Dark::PropCheckbox("Sensor", &phys->sensor);
    changed |= Dark::PropCheckbox("Fixed rotation", &phys->fixedRotation);

    if (!m_surfaces.empty())
    {
        std::vector<std::string> names;
        names.emplace_back("(none)");
        for (const Physics::PhysicsSurface& surface : m_surfaces.surfaces())
            names.push_back(surface.id);
        int surfaceIndex = 0;
        for (int i = 1; i < static_cast<int>(names.size()); ++i)
        {
            if (names[static_cast<size_t>(i)] == phys->surface)
                surfaceIndex = i;
        }
        std::vector<const char*> labels;
        labels.reserve(names.size());
        for (const std::string& name : names)
            labels.push_back(name.c_str());
        if (Dark::PropCombo("Surface", &surfaceIndex, labels.data(), static_cast<int>(labels.size())))
        {
            if (surfaceIndex <= 0)
                phys->surface.clear();
            else
            {
                phys->surface = names[static_cast<size_t>(surfaceIndex)];
                if (const Physics::PhysicsSurface* surface = m_surfaces.find(phys->surface))
                {
                    phys->friction    = surface->friction;
                    phys->restitution = surface->restitution;
                    phys->density     = surface->density;
                    phys->sensor      = surface->sensor;
                }
            }
            changed = true;
        }
        ImGui::TextDisabled("Picking a surface copies its density, friction, and restitution.");
    }

    if (phys->mode == PhysicsBodyMode::Dynamic && (world().has<PlayerMotorComponent>(e) || (so && editorPawn(so->source))))
        ImGui::TextDisabled("This character is driven by its motor. Kinematic keeps that pose.");
    if (phys->sensor)
        ImGui::TextDisabled("Sensors overlap without blocking or falling.");

    if (m_sceneWorld.physics.isBound(e))
        ImGui::TextDisabled(m_playMode ? "Simulating" : "Bound. Falls while Play is on.");
    else
        ImGui::TextDisabled("Not in the physics world.");

    if (ImGui::Button("Save..."))
        savePhysicsWithDialog(e);
    ImGui::SameLine();
    if (ImGui::Button("Load..."))
    {
        if (loadPhysicsWithDialog(e))
            changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Remove"))
    {
        releasePhysicsBody(e);
        world().remove<PhysicsBodyComponent>(e);
        world().remove<PhysicsComponent>(e);
        phys    = nullptr;
        changed = false;
    }

    ImGui::EndDisabled();

    if (changed && phys && !locked)
        rebuildPhysicsBody(e);
}
