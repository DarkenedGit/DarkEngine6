#include "EditorApp.h"

#include "ContentDb/ArchetypeParams.h"
#include "ContentDb/ArchetypeSpawn.h"
#include "ContentDb/ContentDb.h"
#include "ContentDb/SceneObjectSpawn.h"
#include "Scene/SceneSpawn.h"

#include "Editor/EditorInternals.h"
#include "Editor/LocalLightAuthoring.h"
#include "Gameplay/PowerComponents.h"
#include "Play/Carry.h"
#include "Play/SpawnHost.h"
#include "Sky/Environment.h"
#include "Editor/EditorObject.h"
#include "Media/MovieCue.h"
#include "Scene/SceneFile.h"
#include "ECS/Components.h"
#include "Network/Replication.h"
#include "Core/ContentRoots.h"
#include "Core/EntityPins.h"
#include "Core/Log.h"
#include "Save/PersistentId.h"
#include "Core/UiPalette.h"
#include "Ui/Icons.h"
#include "Ui/ImGuiTheme.h"
#include "Input/InputCodes.h"
#include "Collision/StaticCollision.h"
#include "Math/AABox3f.h"
#include "Math/AABox2f.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Math/Quaternion.h"
#include "Math/Sphere3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"
#include "Math/Ray3f.h"

#include <format>
#include "Render/LineMesh.h"
#include "Render/MeshGen.h"
#include "Render/TaaJitter.h"
#include "Render/ModelDraw.h"
#include "Assets/Model.h"
#include "Assets/Material.h"
#include "Particles/ParticleMaterials.h"
#include "Render/GpuResourceCache.h"
#include "Collision/Collision.h"
#include "Animation/AnimGraphTick.h"
#include "Animation/AnimGraphComponent.h"
#include "Weapons/HittableComponent.h"
#include "Sky/CloudVolume.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace Dark;
using namespace Dark::EditorDetail;
using namespace Math;

Entity EditorApp::pickObject(const Ray3f& ray)
{
    Entity best{};
    float bestT = 1e30f;
    world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent& so) {
        const auto* xf = world().get<TransformComponent>(e);
        if (!xf)
            return;
        Collision::RayHit3D hit{};
        if (editorPointOrSpot(so.source) || editorGlobalLight(so.source))
        {
            float range = 8.0f;
            if (const auto* light = world().get<LocalLightComponent>(e))
                range = light->range;
            const float r = editorGlobalLight(so.source) ? 0.45f : Max(0.35f, range * 0.05f);
            hit           = Collision::Intersect(ray, Sphere3f(xf->position, r));
        }
        else if (sceneHasComponent(so.source, "ParticleEmitter"))
        {
            hit = Collision::Intersect(ray, Sphere3f(xf->position, 0.22f));
        }
        else if (sceneHasComponent(so.source, "CloudVolume"))
        {
            CloudShape shape = CloudShape::Ellipsoid;
            if (const CloudVolumeComponent* cloud = world().get<CloudVolumeComponent>(e))
                shape = cloud->desc.shape;
            float t0 = 0.0f;
            float t1 = 0.0f;
            if (intersectCloudVolume(ray, *xf, shape, t0, t1))
            {
                hit.hit   = true;
                hit.t     = t0;
                hit.tExit = t1;
                hit.point = ray.PointAt(t0);
            }
        }
        else if (sceneHasComponent(so.source, "Model"))
        {
            if (const ModelComponent* mc = world().get<ModelComponent>(e))
            {
                const auto model = assets().getAs<Model>(mc->modelAssetID);
                if (model && model->bounds().IsValid())
                {
                    const Vector3f c   = model->bounds().Center();
                    const Vector3f ext = model->bounds().Extents();
                    const Vector3f worldC{
                        xf->position.x + c.x * xf->scale.x,
                        xf->position.y + c.y * xf->scale.y,
                        xf->position.z + c.z * xf->scale.z
                    };
                    const Vector3f worldE{ ext.x * xf->scale.x, ext.y * xf->scale.y, ext.z * xf->scale.z };
                    hit = Collision::Intersect(ray, AABox3f::FromCenterExtents(worldC, worldE));
                }
            }
            if (!hit.hit)
            {
                Vector3f half{ 0.4f, 0.9f, 0.4f };
                if (const HittableComponent* h = world().get<HittableComponent>(e))
                    half = h->halfExtents;
                hit = Collision::Intersect(ray, AABox3f::FromCenterExtents(xf->position + Vector3f{ 0.0f, half.y, 0.0f }, half));
            }
        }
        else
        {
            Vector3f half(0.5f * xf->scale.x, 0.5f * xf->scale.y, 0.5f * xf->scale.z);
            const AABox3f box = AABox3f::FromCenterExtents(xf->position, half);
            hit               = Collision::Intersect(ray, box);
        }
        if (hit.hit && hit.t >= 0.0f && hit.t < bestT)
        {
            bestT = hit.t;
            best  = e;
        }
    });
    world().each<ModelComponent>([&](Entity e, ModelComponent& mc) {
        if (world().has<EditorObjectComponent>(e))
            return;
        if (const TagComponent* tag = world().get<TagComponent>(e))
        {
            if (tag->name == "Shield")
                return;
        }
        const auto* xf = world().get<TransformComponent>(e);
        const auto  model = assets().getAs<Model>(mc.modelAssetID);
        if (!xf || !model || !model->bounds().IsValid())
            return;
        const Vector3f c = model->bounds().Center();
        const Vector3f ext = model->bounds().Extents();
        const Vector3f worldC{
            xf->position.x + c.x * xf->scale.x,
            xf->position.y + c.y * xf->scale.y,
            xf->position.z + c.z * xf->scale.z
        };
        const Vector3f worldE{ ext.x * xf->scale.x, ext.y * xf->scale.y, ext.z * xf->scale.z };
        const Collision::RayHit3D hit = Collision::Intersect(ray, AABox3f::FromCenterExtents(worldC, worldE));
        if (hit.hit && hit.t >= 0.0f && hit.t < bestT)
        {
            bestT = hit.t;
            best  = e;
        }
    });
    return best;
}

Entity EditorApp::pickSelectedGizmo(const Vector2f& mouse, TranslateGizmoAxis& outAxis)
{
    outAxis = TranslateGizmoAxis::None;
    if (m_sceneMode != SceneMode::Scene3D || !m_selected.valid())
        return {};

    const auto* xf = world().get<TransformComponent>(m_selected);
    if (!xf)
        return {};

    const float vw = static_cast<float>(renderer().width());
    const float vh = static_cast<float>(renderer().height());
    if (vw < 1.0f || vh < 1.0f)
        return {};

    TranslateGizmoStyle style{};
    style.selected = true;
    outAxis = EditorDetail::pickTranslateGizmo(m_camera, xf->position, mouse, vw, vh, style);
    return outAxis != TranslateGizmoAxis::None ? m_selected : Entity{};
}

void EditorApp::drawTranslateGizmos()
{
    if (m_sceneMode != SceneMode::Scene3D || !m_imgui.isReady() || !m_selected.valid())
        return;
    const auto* xf = world().get<TransformComponent>(m_selected);
    if (!xf)
        return;
    const float vw = static_cast<float>(renderer().width());
    const float vh = static_cast<float>(renderer().height());
    if (vw < 1.0f || vh < 1.0f)
        return;

    TranslateGizmoStyle style{};
    style.selected  = true;
    style.highlight = (m_gizmoDragAxis != TranslateGizmoAxis::None) ? m_gizmoDragAxis : m_gizmoHover;
    drawTranslateGizmo(m_camera, xf->position, vw, vh, style);
}

void EditorApp::applyGizmoDrag(const Ray3f& ray)
{
    if (m_gizmoDragAxis == TranslateGizmoAxis::None || !m_selected.valid() || netClientLocked())
        return;
    auto* xf = world().get<TransformComponent>(m_selected);
    if (!xf)
        return;
    Vector3f now{};
    if (!translateDragPoint(m_gizmoDragAxis, ray, m_gizmoDragStart, m_camera.GetLook(), now))
        return;
    xf->position = applyTranslateDrag(m_gizmoDragAxis, m_gizmoDragStart, m_gizmoGrabPoint, now, m_gridSnap);
    syncGlowPairPosition(world(), m_selected);
    if (ParticleEmitterComponent* pe = world().get<ParticleEmitterComponent>(m_selected); pe && pe->runtime)
        pe->runtime->setTransform(xf->position, xf->rotation);
}

Entity EditorApp::spawnObject(
    std::string_view archetypeId,
    const Vector3f& pos,
    const Vector3f& scale,
    const Quaternion& rot,
    const float color[4],
    const ParticleEmitterDesc* particleDesc,
    const SceneObjectData* authored,
    bool registerNet,
    bool editorObject)
{
    if (netClientLocked())
        return {};

    SceneObjectData built{};
    if (authored)
        built = *authored;
    if (built.archetype.empty())
        built.archetype = std::string(archetypeId);
    built.position = pos;
    built.rotation = rot;
    built.scale    = scale;
    copyColor(built.color, color);
    const bool lightType   = editorPointOrSpot(built);
    const bool globalLight = editorGlobalLight(built);
    const bool emitterType = sceneHasComponent(built, "ParticleEmitter");
    const bool pawnType    = editorPawn(built);
    const bool modelType   = sceneHasBehavior(built, "model");
    const bool waterType   = sceneHasComponent(built, "Water");
    const bool cloudType   = sceneHasComponent(built, "CloudVolume");
    const bool streamType  = sceneHasComponent(built, "Stream");
    const bool spawnerType = sceneHasComponent(built, "Spawner");
    const bool movieType   = sceneHasComponent(built, "Movie");
    if (m_sceneMode == SceneMode::Scene3D && editorShownInMode(built, "3d") && !emitterType && !lightType && !globalLight && !pawnType
        && !modelType && !waterType && !cloudType && !streamType && !spawnerType && !movieType && built.position.y < 0.5f * scale.y)
        built.position.y = 0.5f * scale.y;
    if (particleDesc)
        assignSceneParticle(built, *particleDesc);

    ContentError err;
    const Entity e = instantiateSceneObject(archetypeHost(), built, &err);
    if (!e.valid())
    {
        DE_LOG_WARN("Editor: spawn {} failed ({})", built.archetype, err.message);
        return {};
    }
    const std::string label = editorArchetypeLabel(built.archetype);
    if (TagComponent* tag = world().get<TagComponent>(e))
        tag->name = label;

    EditorObjectComponent so{};
    copyColor(so.color, color);
    const std::string pickup = scenePickup(built);
    if (!pickup.empty())
    {
        so.pickup      = pickup;
        so.pickupCount = scenePickupCount(built);
    }
    const std::string dialogue = sceneDialogue(built);
    if (!dialogue.empty())
        so.dialogue = dialogue;
    so.source = built;
    if (editorObject)
        world().emplace<EditorObjectComponent>(e, so);

    if (world().has<PhysicsComponent>(e))
        rebuildPhysicsBody(e);
    else if (modelType || pawnType)
        tryLoadModelPhysics(e);
    if (authored)
        applySceneActor(world(), e, built, nullptr, nullptr);
    m_selected = e;
    const std::string prefabName = editorNetPrefabName(built);
    if (registerNet && isNetPrefabName(prefabName))
        network().registerEntity(world(), e, prefabFromName(prefabName), ClientId::Host, packRgba8(so.color));
    if (!m_suspendLiveStamp && !lightType && !globalLight && !cloudType)
    {
        if (m_playMode)
            stampSpawned(world(), e, built.archetype.c_str());
        else
            stampProceduralId(world(), e, std::format("editor/live/{}", m_liveStamp++), built.archetype.c_str());
    }
    DE_LOG_INFO("Editor: spawn {} #{}", built.archetype, e.id());
    return e;
}

Entity EditorApp::placeAtCursor()
{
    std::string id = m_placeArchetype.empty() ? std::string("core:cube") : m_placeArchetype;
    if (m_sceneMode == SceneMode::Scene2D)
    {
        if (const Archetype* archetype = findArchetype(id); !archetype || !archetypeVisibleInMode(*archetype, "2d"))
            id = "core:platform";
        Vector2f p{};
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
        return e;
    }

    Vector3f hit{};
    const bool uiMouse = m_imgui.isReady() && m_imgui.wantCaptureMouse();
    bool ok = false;
    if (!uiMouse)
        ok = groundHitFromMouse(hit);
    if (!ok)
    {
        Ray3f ray(m_camera.GetPosition(), m_camera.GetLook());
        ok = groundHitFromRay(ray, hit);
    }
    if (!ok)
    {
        DE_LOG_WARN("Editor: place failed (no ground hit)");
        return {};
    }
    return placeAtWorld(id, hit, nullptr);
}

Entity EditorApp::placeAtWorld(std::string_view archetypeId, Vector3f hit, const SceneObjectData* authored)
{
    if (archetypeId.empty())
        return {};
    if (m_gridSnap > 0.0f)
    {
        hit.x = snap(hit.x, m_gridSnap);
        hit.z = snap(hit.z, m_gridSnap);
    }
    SceneObjectData probe{};
    probe.archetype = std::string(archetypeId);
    const float groundY = hit.y;
    float lightCol[4]{};
    defaultLightColor(lightCol);
    float pawnCol[4]{ 0.35f, 0.85f, 0.72f, 1.0f };
    float spawnerCol[4]{ 1.0f, 0.62f, 0.15f, 1.0f };
    float movieCol[4]{ 0.25f, 0.45f, 0.95f, 1.0f };
    if (sceneHasBehavior(probe, "ai.hunter"))
    {
        pawnCol[0] = 0.85f;
        pawnCol[1] = 0.28f;
        pawnCol[2] = 0.22f;
    }
    else if (sceneHasBehavior(probe, "ai.wolf"))
    {
        pawnCol[0] = 0.52f;
        pawnCol[1] = 0.46f;
        pawnCol[2] = 0.40f;
    }
    float chosen[4];
    const float* palette = kPalette[m_colorIndex % kPaletteCount];
    copyColor(chosen, editorPointOrSpot(probe) ? lightCol : (editorPawn(probe) ? pawnCol : palette));
    if (sceneHasComponent(probe, "Spawner"))
        copyColor(chosen, spawnerCol);
    else if (sceneHasComponent(probe, "Movie"))
        copyColor(chosen, movieCol);
    if (editorDefaultColor(archetypeId, chosen))
    {
    }
    Vector3f scale(1, 1, 1);
    const bool modelType = sceneHasBehavior(probe, "model");
    if (editorPointOrSpot(probe))
        hit.y += 1.5f;
    else if (sceneHasComponent(probe, "ParticleEmitter"))
        hit.y = 0.5f;
    else if (editorPawn(probe))
        hit.y += 0.5f;
    else if (modelType)
        hit.y = groundY;
    else if (sceneHasComponent(probe, "Water"))
    {
        scale = Vector3f(48.0f, 2.0f, 48.0f);
        hit.y = groundY;
    }
    else if (sceneHasComponent(probe, "Stream"))
        hit.y = groundY;
    else if (sceneHasComponent(probe, "CloudVolume"))
    {
        scale = Vector3f(96.0f, 28.0f, 96.0f);
        hit.y = groundY + 32.0f;
    }
    else if (sceneHasComponent(probe, "Spawner") || sceneHasComponent(probe, "Movie"))
    {
        scale = Vector3f(0.8f, 0.8f, 0.8f);
        hit.y = groundY + 0.5f * scale.y;
    }
    else if (!editorDefaultScale(archetypeId, scale))
        hit.y = 0.5f * scale.y;
    else
        hit.y = 0.5f * scale.y;
    const Quaternion rot = (sceneLightKind(probe) == "spot") ? defaultSpotRotation() : Quaternion::IDENTITY;
    const Entity e = spawnObject(archetypeId, hit, scale, rot, chosen, nullptr, authored);
    if (!e.valid())
        return {};
    if (modelType)
    {
        if (TransformComponent* xf = world().get<TransformComponent>(e))
        {
            if (const ModelComponent* mc = world().get<ModelComponent>(e))
            {
                const auto model = assets().getAs<Model>(mc->modelAssetID);
                if (model && model->bounds().IsValid())
                    xf->position.y = groundY - model->bounds().Min.y * xf->scale.y;
                else
                    xf->position.y = groundY + 0.5f * xf->scale.y;
            }
        }
    }
    if (const TransformComponent* xf = world().get<TransformComponent>(e))
        audio().play3D(m_sfxPlace, xf->position, 0.65f);
    else
        audio().play3D(m_sfxPlace, hit, 0.65f);
    return e;
}

ArchetypeSpawnHost EditorApp::archetypeHost()
{
    SpawnServices services;
    services.world                = &world();
    services.assets               = &assets();
    services.pins                 = &pins();
    services.renderer             = &renderer();
    services.audio                = &audio();
    services.ground               = &m_sceneWorld.ground;
    services.ai                   = &m_ai;
    services.ensureMesh           = &EditorApp::ensureArchetypeMesh;
    services.ensurePrimitive      = &EditorApp::ensureArchetypePrimitive;
    services.bindParticleMaterial = &EditorApp::bindArchetypeParticles;
    services.onWeaponHit          = &EditorApp::onPlayWeaponHitThunk;
    services.weaponHitUser        = this;
    services.user                 = this;
    services.crows                = &m_play.crows();
    services.crowTerrain          = &m_sceneWorld.terrain;
    return makeSpawnHost(services);
}

bool EditorApp::ensureArchetypeMesh(void* user, Entity entity)
{
    return ensureArchetypePrimitive(user, entity, "none");
}

bool EditorApp::ensureArchetypePrimitive(void* user, Entity entity, const char* primitive)
{
    auto* app = static_cast<EditorApp*>(user);
    if (!app || !entity.valid() || !app->world().alive(entity))
        return false;
    MeshComponent mc{};
    mc.matAssetID  = app->m_propMaterial ? app->m_propMaterial->id : NULL_ASSET;
    mc.meshAssetID = NULL_ASSET;
    if (primitive && std::strcmp(primitive, "sphere") == 0)
        mc.primitive = PrimitiveMesh::Sphere;
    else if (primitive && std::strcmp(primitive, "cross") == 0)
        mc.primitive = PrimitiveMesh::Cross;
    else if (primitive && std::strcmp(primitive, "none") == 0)
        mc.primitive = PrimitiveMesh::None;
    else
        mc.primitive = PrimitiveMesh::Cube;
    if (const ArchetypeParamsComponent* params = app->world().get<ArchetypeParamsComponent>(entity))
        mc.emissive = params->emissive;
    setMeshComponent(app->world(), app->pins(), app->assets(), entity, mc);
    return true;
}

bool EditorApp::bindArchetypeParticles(void* user, Entity entity, bool ribbon)
{
    auto* app = static_cast<EditorApp*>(user);
    if (!app || !entity.valid() || !app->world().alive(entity))
        return false;
    ParticleEmitterComponent* emitter = app->world().get<ParticleEmitterComponent>(entity);
    if (!emitter)
        return false;
    if (AssetRef<Material> sprite = internParticleSpriteMaterial(app->assets(), ribbon))
    {
        app->renderer().gpuResources().ensureMaterial(sprite);
        emitter->matAssetID = sprite->id;
    }
    pinParticleEmitter(app->pins(), app->assets(), *emitter);
    return true;
}

Entity EditorApp::spawnAuthoredArchetype(const SceneObjectData& authored, bool select)
{
    if (netClientLocked() || authored.archetype.empty())
        return {};
    const ArchetypeSpawnHost host = archetypeHost();
    ArchetypeSpawnPose pose{};
    pose.position = authored.position;
    pose.rotation = authored.rotation;
    const bool zeroScale = authored.scale.x == 0.0f && authored.scale.y == 0.0f && authored.scale.z == 0.0f;
    pose.scale    = zeroScale ? Vector3f{ 1.0f, 1.0f, 1.0f } : authored.scale;
    pose.color[0] = 0.15f;
    pose.color[1] = 0.75f;
    pose.color[2] = 0.72f;
    pose.color[3] = 1.0f;
    ContentError err;
    const Entity e = instantiateArchetype(host, authored.archetype, pose, authored.overridesJson, &err);
    if (!e.valid())
    {
        DE_LOG_WARN("Editor: archetype '{}' failed ({})", authored.archetype, err.message);
        return {};
    }
    EditorObjectComponent so{};
    so.color[0] = pose.color[0];
    so.color[1] = pose.color[1];
    so.color[2] = pose.color[2];
    so.color[3] = pose.color[3];
    so.source           = authored;
    so.source.archetype = authored.archetype;
    world().emplace<EditorObjectComponent>(e, so);
    if (select)
        m_selected = e;
    if (const Archetype* arch = findArchetype(authored.archetype); arch && arch->replicate)
        network().registerEntity(world(), e, NetPrefab::Unknown, ClientId::Host, packRgba8(so.color), replicationIndex(arch->name));
    if (!m_suspendLiveStamp)
    {
        if (m_playMode)
            stampSpawned(world(), e, authored.archetype);
        else
            stampProceduralId(world(), e, std::format("editor/live/{}", m_liveStamp++), authored.archetype);
    }
    DE_LOG_INFO("Editor: spawn archetype {} #{}", authored.archetype, e.id());
    return e;
}

Entity EditorApp::spawnPlaceholder(const SceneObjectData& authored)
{
    float col[4] = { 1.0f, 0.15f, 0.75f, 1.0f };
    Vector3f scale = authored.scale;
    if (scale.x == 0.0f && scale.y == 0.0f && scale.z == 0.0f)
        scale = Vector3f{ 1.0f, 1.0f, 1.0f };
    SceneObjectData marker = authored;
    marker.archetype = "core:cube";
    const Entity e = spawnObject("core:cube", authored.position, scale, authored.rotation, col, nullptr, &marker, false, true);
    if (!e.valid())
        return {};
    if (EditorObjectComponent* so = world().get<EditorObjectComponent>(e))
    {
        so->source = authored;
        if (!authored.archetype.empty())
            so->source.archetype = authored.archetype;
    }
    if (TagComponent* tag = world().get<TagComponent>(e))
        tag->name = "Missing";
    return e;
}

Entity EditorApp::placeArchetypeAtWorld(const std::string& archetypeId, Vector3f hit, const SceneObjectData* authored)
{
    return placeAtWorld(archetypeId, hit, authored);
}

Entity EditorApp::placeArchetypeAtCursor()
{
    Vector3f hit{};
    bool ok = groundHitFromMouse(hit);
    if (!ok)
    {
        Ray3f ray(m_camera.GetPosition(), m_camera.GetLook());
        ok = groundHitFromRay(ray, hit);
    }
    if (!ok)
    {
        DE_LOG_WARN("Editor: place failed (no ground hit)");
        return {};
    }
    return placeArchetypeAtWorld(m_placeArchetype, hit, nullptr);
}

Entity EditorApp::placeGlowProp()
{
    if (m_sceneMode == SceneMode::Scene2D)
        return {};

    Vector3f hit{};
    bool ok = groundHitFromMouse(hit);
    if (!ok)
    {
        Ray3f ray(m_camera.GetPosition(), m_camera.GetLook());
        ok = groundHitFromRay(ray, hit);
    }
    if (!ok)
    {
        DE_LOG_WARN("Editor: glow prop place failed (no ground hit)");
        return {};
    }
    if (m_gridSnap > 0.0f)
    {
        hit.x = snap(hit.x, m_gridSnap);
        hit.z = snap(hit.z, m_gridSnap);
    }
    hit.y += 1.5f;

    float col[4]{};
    defaultLightColor(col);
    SceneObjectData meshAuthored{};
    sceneWriteEmissive(meshAuthored, 1.0f);
    const Entity meshE    = spawnObject("core:sphere", hit, Vector3f(1, 1, 1), Quaternion::IDENTITY, col, nullptr, &meshAuthored, false);
    const Entity lightE   = spawnObject("core:point_light", hit, Vector3f(1, 1, 1), Quaternion::IDENTITY, col, nullptr);
    if (lightE.valid())
    {
        if (auto* light = world().get<LocalLightComponent>(lightE))
            light->emissiveMesh = meshE;
        audio().play3D(m_sfxPlace, hit, 0.65f);
    }
    return lightE.valid() ? lightE : meshE;
}

void EditorApp::ensureGlobalLights()
{
    if (m_sceneMode != SceneMode::Scene3D)
        return;

    bool haveAmbient     = false;
    bool haveDirectional = false;
    world().each<EditorObjectComponent>([&](Entity, EditorObjectComponent& so) {
        if (sceneLightKind(so.source) == "ambient")
            haveAmbient = true;
        if (sceneLightKind(so.source) == "directional")
            haveDirectional = true;
    });

    const Entity prev = m_selected;
    if (!haveAmbient)
    {
        float col[4] = { 0.22f, 0.22f, 0.22f, 1.0f };
        spawnObject("core:ambient_light", Vector3f(-4.0f, 6.0f, 4.0f), Vector3f(1, 1, 1), Quaternion::IDENTITY, col, nullptr);
    }
    if (!haveDirectional)
    {
        float col[4] = { 1.0f, 0.96f, 0.88f, 1.0f };
        spawnObject("core:directional_light", Vector3f(4.0f, 8.0f, -4.0f), Vector3f(1, 1, 1), defaultDirectionalRotation(), col, nullptr);
    }
    m_selected = prev;
}

void EditorApp::applySkyToLights()
{
    if (m_sceneMode != SceneMode::Scene3D)
        return;

    Vector3f dir = m_sceneWorld.env.lightDir();
    if (dir.MagnitudeSqrd() <= 1.0e-8f)
        dir = Vector3f(0.35f, 0.85f, -0.35f);
    dir.Normalize();
    const Vector3f up = (fabsf(dir.y) > 0.92f) ? Vector3f(0.0f, 0.0f, 1.0f) : Vector3f(0.0f, 1.0f, 0.0f);
    const Quaternion rot = Quaternion::FromLookRotation(dir, up);
    const Vector3f sunCol = m_sceneWorld.env.lightColor();
    const Vector3f ambCol = m_sceneWorld.env.ambientColor();

    world().each<DirectionalLightComponent>([&](Entity e, DirectionalLightComponent& d) {
        d.color = sunCol;
        if (TransformComponent* xf = world().get<TransformComponent>(e))
            xf->rotation = rot;
        if (EditorObjectComponent* so = world().get<EditorObjectComponent>(e))
        {
            so->color[0] = sunCol.x;
            so->color[1] = sunCol.y;
            so->color[2] = sunCol.z;
        }
    });
    world().each<AmbientLightComponent>([&](Entity e, AmbientLightComponent& a) {
        a.color = ambCol;
        if (EditorObjectComponent* so = world().get<EditorObjectComponent>(e))
        {
            so->color[0] = ambCol.x;
            so->color[1] = ambCol.y;
            so->color[2] = ambCol.z;
        }
    });
}

void EditorApp::gatherEditorLighting(Vector3f& lightDir, Vector3f& lightColor, Vector3f& ambientColor)
{
    lightDir     = Vector3f(0.35f, 0.85f, -0.35f);
    lightDir.Normalize();
    lightColor   = Vector3f(1.0f, 0.96f, 0.88f);
    ambientColor = Vector3f(0.22f, 0.22f, 0.22f);

    world().each<DirectionalLightComponent>([&](Entity e, DirectionalLightComponent& d) {
        if (!d.enabled)
            return;
        if (const auto* xf = world().get<TransformComponent>(e))
            lightDir = directionalLightDir(*xf);
        lightColor = Vector3f(d.color.x * d.intensity, d.color.y * d.intensity, d.color.z * d.intensity);
    });
    world().each<AmbientLightComponent>([&](Entity, AmbientLightComponent& a) {
        if (!a.enabled)
            return;
        ambientColor = Vector3f(a.color.x * a.intensity, a.color.y * a.intensity, a.color.z * a.intensity);
    });
}

void EditorApp::deleteSelected()
{
    if (netClientLocked() || !m_selected.valid())
        return;
    if (const EditorObjectComponent* so = findObject(m_selected); so && editorGlobalLight(so->source))
    {
        DE_LOG_WARN("Editor: ambient / directional lights cannot be deleted");
        return;
    }
    audio().play2D(m_sfxDelete, 0.55f);
    if (world().get<SpawnerComponent>(m_selected))
        destroySpawnedUnits(m_selected);

    Entity extra{};
    if (auto* light = world().get<LocalLightComponent>(m_selected))
        extra = light->emissiveMesh;
    else
        extra = lightOwningGlowMesh(world(), m_selected);

    auto eraseOne = [&](Entity e) {
        if (!e.valid() || !world().alive(e))
            return;
        if (world().has<NetworkedComponent>(e))
        {
            network().unregisterEntity(world(), e);
            return;
        }
        releasePhysicsBody(e);
        onEntityRemoved(world(), e, &pins());
        world().destroyEntity(e);
    };

    const Entity primary = m_selected;
    eraseOne(primary);
    if (extra.valid() && extra.id() != primary.id())
        eraseOne(extra);
    m_selected = {};
    m_dragging = false;
    m_gizmoDragAxis    = TranslateGizmoAxis::None;
    m_gizmoHover       = TranslateGizmoAxis::None;
    m_gizmoHoverEntity = {};
    m_undo.dropDead();
    DE_LOG_INFO("Editor: deleted ({} remaining)", editorObjectCount());
}

void EditorApp::selectNext(int delta)
{
    std::vector<Entity> ents;
    collectEditorEntities(ents);
    if (ents.empty())
    {
        m_selected = {};
        return;
    }
    int idx = 0;
    if (m_selected.valid())
    {
        for (size_t i = 0; i < ents.size(); ++i)
            if (ents[i].id() == m_selected.id())
            {
                idx = static_cast<int>(i);
                break;
            }
        idx += delta;
    }
    const int n = static_cast<int>(ents.size());
    idx = ((idx % n) + n) % n;
    m_selected = ents[static_cast<size_t>(idx)];
}

void EditorApp::cyclePlaceType(int delta)
{
    const char* modeName = (m_sceneMode == SceneMode::Scene2D) ? "2d" : "3d";
    std::vector<std::string> ids;
    for (const Archetype& archetype : archetypes())
    {
        if (archetypeVisibleInMode(archetype, modeName))
            ids.push_back(archetype.name);
    }
    std::sort(ids.begin(), ids.end(), [](const std::string& a, const std::string& b) {
        const Archetype* aa = findArchetype(a);
        const Archetype* bb = findArchetype(b);
        const std::string ah = aa ? aa->editor.hotkey : std::string{};
        const std::string bh = bb ? bb->editor.hotkey : std::string{};
        if (ah.empty() != bh.empty())
            return !ah.empty();
        if (ah != bh)
            return ah < bh;
        return a < b;
    });
    if (ids.empty())
        return;
    int idx = 0;
    for (int i = 0; i < static_cast<int>(ids.size()); ++i)
    {
        if (ids[static_cast<size_t>(i)] == m_placeArchetype)
            idx = i;
    }
    const int n = static_cast<int>(ids.size());
    idx = ((idx + delta) % n + n) % n;
    m_placeArchetype = ids[static_cast<size_t>(idx)];
    DE_LOG_INFO("Editor: place type = {}", m_placeArchetype);
}

void EditorApp::cycleSelectedColor()
{
    m_colorIndex = (m_colorIndex + 1) % kPaletteCount;
    const float* col = kPalette[m_colorIndex];
    if (EditorObjectComponent* so = findObject(m_selected))
    {
        copyColor(so->color, col);
        if (auto* light = world().get<LocalLightComponent>(m_selected))
            light->color = Vector3f(col[0], col[1], col[2]);
        if (auto* dir = world().get<DirectionalLightComponent>(m_selected))
            dir->color = Vector3f(col[0], col[1], col[2]);
        if (auto* amb = world().get<AmbientLightComponent>(m_selected))
            amb->color = Vector3f(col[0], col[1], col[2]);
    }
}

void EditorApp::clearScene()
{
    if (netSceneLocked())
        return;
    destroyBuildingFixtures();
    // The old walk bake points at the old terrain. Nothing paths or draws it until the next bake.
    m_ai.clearLevel();
    std::vector<Entity> ents;
    collectEditorEntities(ents);
    for (Entity e : ents)
    {
        if (world().has<NetworkedComponent>(e))
            network().unregisterEntity(world(), e);
        else if (world().alive(e))
        {
            releasePhysicsBody(e);
            onEntityRemoved(world(), e, &pins());
            world().destroyEntity(e);
        }
    }
    m_selected = {};
    m_play.sceneQuest().clear();
    m_sceneBuildings.clear();
    m_play.buildingContainers().clear();
    m_play.buildingHides().clear();
    m_play.buildingDoors().clear();
    m_play.buildingCameras().clear();
    m_play.buildingLabels().clear();
    m_play.clearFacility();
    m_dragging = false;
    if (m_playMode)
        setPlayMode(false);
    world().bumpGeneration();
    m_scene.discardTemporalHistory();
    m_undo.clear();
}
