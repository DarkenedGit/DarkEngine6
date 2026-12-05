#include "EditorApp.h"

#include "EditorUi/EnginePanels.h"

#include "Play/HunterTick.h"
#include "Character/SkillCatalog.h"
#include "Gameplay/ThrowableCatalog.h"
#include "Editor/EditorInternals.h"
#include "Editor/EditorObject.h"
#include "Editor/SandboxEditors.h"
#include "Scene/SceneFile.h"
#include "ECS/Components.h"
#include "Network/Replication.h"
#include "Core/Log.h"
#include "Core/UiPalette.h"
#include "Ui/Icons.h"
#include "Ui/ImGuiTheme.h"
#include "Input/InputCodes.h"
#include "Scene/EntityInput.h"
#include "Collision/HitResult.h"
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
#include "Render/LineMesh.h"
#include "Render/MeshGen.h"
#include "Render/TaaJitter.h"
#include "Render/ModelDraw.h"
#include "Render/GpuResourceCache.h"
#include "Render/GpuUpload.h"
#include "Render/FrameFeatures.h"
#include "Assets/Material.h"
#include "Assets/Model.h"
#include "Animation/AnimGraphTick.h"
#include "Animation/AnimGraphComponent.h"

#include <imgui.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace Dark;
using namespace Dark::EditorDetail;
using namespace Math;

void EditorApp::registerActions()
{
    ActionMap& a = input().actions();
    a.clear();

    // Editor commands first. The player file loads second and replaces any action it names.
    if (!applyEditorInputFile(a))
        DE_LOG_ERROR(LogCategory::Input, "Editor: editor input file was not applied");

    if (!applyPlayerInputFile(a, "editor"))
        DE_LOG_ERROR(LogCategory::Input, "Editor: player input file was not applied");

    DE_LOG_INFO(
        "Editor: F3 toggle 2D/3D | F2 particle UI | F4 animation UI | F8 HSM UI | F1 fill F6 lighting F7 shadows | F11 G-buffer | "
        "1-7 place type | P place | 6 Player 7 Hunter | F12 play | MMB/RMB pan (2D) | wheel zoom | Ctrl+S/O save/load | C color | Del delete");
}

void EditorApp::ensurePlayReticle()
{
    if (m_tracerModelId != NULL_ASSET)
        return;

    MeshData tracerData;
    if (!CreateSphere(tracerData, 0.5f, 8, 12))
    {
        DE_LOG_ERROR(LogCategory::Render, "EditorApp: projectile tracer mesh failed");
        return;
    }
    AssetRef<Material> tracerMat = internSolidMaterial(assets(), 255, 196, 48, 255, "runtime:/editor/tracer-mat");
    AssetRef<Model> tracerModel  = internAndUploadProceduralModel(renderer(), assets(), std::move(tracerData), tracerMat, "runtime:/editor/tracer");
    if (tracerModel)
        m_tracerModelId = tracerModel->id;
    else
        DE_LOG_ERROR(LogCategory::Render, "EditorApp: projectile tracer model failed");
}

void EditorApp::onInit()
{
    m_playHooks.fill       = &EditorApp::fillPlayHost;
    m_playHooks.user       = this;
    m_playHooks.tickExtras = &EditorApp::tickPlayExtras;
    m_play.bind(m_playHooks.fill, m_playHooks.user);
    m_dialogue.bind(&EditorApp::fillDialogueHost, this);
    m_movie.bind(&EditorApp::fillMovieHost, this);
    registerEnginePanels(m_registry, this, &EditorApp::drawEngineParticlePanel, &m_showParticlePanel, &EditorApp::drawEngineAnimPanel, &m_showAnimPanel, &EditorApp::drawEngineHsmPanel,
                         &m_showHsmPanel, &EditorApp::drawEngineDialoguePanel, &m_showDialoguePanel, &EditorApp::drawEngineAudioPanel, &m_showAudioPanel);
    registerSandboxInspectors(m_registry, this);
    m_sceneWorld.water.params() = defaultWaterParams(0.0f);
    DE_LOG_INFO("EditorApp: init");
    m_features.echo.loadChirp();
    m_sceneWorld.ground.loadFromContent();
    skillCatalog().loadFromContent();
    throwableCatalog().loadFromContent();
    ensurePhysicsWorld();
    registerActions();

    m_ai.setHunterHitReactionSettings(defaultHunterHitReaction());

    if (!createSceneTargets())
        return;
    renderer().debugState().decalsEnabled = true;

    {
        SceneRendererDesc sceneDesc{};
        sceneDesc.logTag = "EditorApp";
        registerCoreFeatures(m_scene.features(), m_scene);
        registerSkyFeatures(m_scene.features(), m_sky);
        registerShadowFeature(m_scene, m_shadowFeature);
        if (!m_scene.init(renderer(), sceneDesc))
        {
            requestQuit();
            return;
        }
        if (!m_features.create(renderer(), m_scene, m_frameComposer, "Editor"))
        {
            m_features.release(m_scene, m_frameComposer);
            requestQuit();
            return;
        }
        m_waterRendering.create(renderer(), "EditorApp", false);
        if (!m_terrainPipeline.create(renderer().device()))
        {
            DE_LOG_FATAL("EditorApp: TerrainPipeline create failed");
            requestQuit();
            return;
        }
        m_foliagePipeline.create(renderer().device());
        if (!m_grassPipeline.create(renderer()))
        {
            DE_LOG_ERROR(LogCategory::Render, "EditorApp: grass pipeline create failed");
            applyAuthoredGrass();
        }
        if (!m_drawList.create(renderer().device()))
            DE_LOG_ERROR(LogCategory::Render, "EditorApp: instanced mesh pipeline failed; static draws stay immediate");
        if (!m_skinnedInstances.create(renderer().device()))
            DE_LOG_ERROR(LogCategory::Render, "EditorApp: skinned instancing unavailable; skinned draws stay immediate");
        m_foliagePrototypes.create(renderer(), assets());
    }
    if (!m_linePipeline.create(renderer().device()))
    {
        DE_LOG_FATAL("EditorApp: line pipeline failed");
        requestQuit();
        return;
    }
    {
        if (!m_linePipeline3D.create(renderer().device(), renderer().sceneColorFormat()))
        {
            DE_LOG_FATAL("EditorApp: 3D line pipeline failed");
            requestQuit();
            return;
        }
    }
    if (!pumpBootFrame())
        return;
    if (!pumpBootFrame())
        return;
    if (!m_particleRenderer.create(renderer(), assets()))
    {
        DE_LOG_FATAL("EditorApp: particle renderer failed");
        requestQuit();
        return;
    }
    if (!m_play.feedback().splats.create(renderer()))
        DE_LOG_ERROR("EditorApp: blood splat pool failed");
    m_play.feedback().blood.setDesc(playBloodBurstDesc());
    m_play.feedback().blood.stop(true);
    if (!m_gpuParticles.create(renderer()))
        DE_LOG_ERROR(LogCategory::Render, "EditorApp: GPU particle system failed");
    if (!m_leafRenderer.create(renderer(), assets()))
        DE_LOG_ERROR(LogCategory::Render, "EditorApp: leaf renderer failed");
    if (!pumpBootFrame())
        return;
    if (!m_imgui.init(window(), renderer(), "editor_imgui.ini", true, UiAccent::Editor, false))
    {
        DE_LOG_WARN("EditorApp: ImGui init failed — particle UI disabled");
    }
    if (!m_rml.init(renderer()))
        DE_LOG_WARN("EditorApp: RmlUi init failed");
    loadTypeIcons();

    {
        MeshData data;
        CreateCube(data, 1.0f);
        m_cubeMesh   = Mesh::Create(renderer(), data);
    }

    {
        MeshData data;
        CreateSphere(data, 0.5f, 16, 24);
        m_sphereMesh = Mesh::Create(renderer(), data);
    }
    ensurePlayReticle();

    {
        MeshData data;
        CreateGroundPlane(data, 40.0f, 0.0f, 10.0f);
        m_groundMesh = Mesh::Create(renderer(), data);
    }

    {
        LineMeshData data;
        CreateGridLines(data, 20.0f, 40, 0.01f);
        m_gridMesh = LineMesh::Create(renderer(), data);
    }

    {
        LineMeshData data;
        if (CreateSphereOutline(data, 3, 32))
            m_pointLightGizmo = LineMesh::Create(renderer(), data);
        else
            DE_LOG_ERROR(LogCategory::Render, "EditorApp: point light gizmo outline failed");
    }
    {
        LineMeshData data;
        if (CreateConeOutline(data, 16))
            m_spotLightGizmo = LineMesh::Create(renderer(), data);
        else
            DE_LOG_ERROR(LogCategory::Render, "EditorApp: spot light gizmo outline failed");
    }
    {
        LineMeshData data;
        data.positions.push_back(Vector3f(0.0f, 0.0f, 0.0f));
        data.positions.push_back(Vector3f(0.0f, 0.0f, 1.0f));
        data.indices.push_back(0);
        data.indices.push_back(1);
        m_dirLightGizmo = LineMesh::Create(renderer(), data);
    }
    {
        LineMeshData data;
        if (CreateBoxOutline(data))
            m_cloudBoxGizmo = LineMesh::Create(renderer(), data);
        else
            DE_LOG_ERROR(LogCategory::Render, "EditorApp: cloud box gizmo outline failed");
    }

    m_propMaterial = std::make_shared<Material>();
    if (!m_propMaterial->createFromAlbedoPath(assets(), "textures/dark_engine_cube.png", 80, 160, 220))
    {
        DE_LOG_FATAL("EditorApp: prop material failed");
        requestQuit();
        return;
    }
    m_propMaterial = assets().internMaterial(m_propMaterial);
    if (!m_propMaterial || m_propMaterial->id == NULL_ASSET || !renderer().gpuResources().ensureMaterial(m_propMaterial))
    {
        DE_LOG_FATAL("EditorApp: intern/ensure prop material failed");
        requestQuit();
        return;
    }

    m_groundMaterial = std::make_shared<Material>();
    // White 1x1 — albedo is baseColor. sRGB 115/122/133 matches the old 0.45/0.48/0.52 UNORM look after IEC OETF.
    if (!m_groundMaterial->createSolid(assets(), 255, 255, 255, 255))
    {
        DE_LOG_FATAL("EditorApp: ground material failed");
        requestQuit();
        return;
    }
    m_groundMaterial->setBaseColorFromSrgb8(115, 122, 133);
    m_groundMaterial = assets().internMaterial(m_groundMaterial);
    if (!m_groundMaterial || m_groundMaterial->id == NULL_ASSET || !renderer().gpuResources().ensureMaterial(m_groundMaterial))
    {
        DE_LOG_FATAL("EditorApp: intern/ensure ground material failed");
        requestQuit();
        return;
    }
    m_shadowFeature.publishShadowMaps(renderer());

    const float aspect = (renderer().height() > 0)
        ? static_cast<float>(renderer().width()) / static_cast<float>(renderer().height())
        : 1.0f;
    m_camera.SetLens(1.04719755f, aspect, 0.05f, 1.0e4f);
    m_camera.LookAt(Vector3f(8.0f, 6.0f, -10.0f), Vector3f(0.0f, 0.0f, 0.0f), Vector3f(0.0f, 1.0f, 0.0f));
    m_camera2D.SetViewportSize(static_cast<float>(renderer().width()), static_cast<float>(renderer().height()));
    m_camera2D.SetOrthoHeight(16.0f);
    m_camera2D.SetClipPlanes(0.0f, 80.0f);

    newScene3D();
    if (!config().cliScene.empty() && !m_cliJoin)
    {
        // -scene:<file>, the same argument Sandbox reads. Async when the IO lane is on.
        m_pendingScenePath = defaultScenePath(config().cliScene);
        DE_LOG_INFO("Editor: opening '{}' from -scene:", m_pendingScenePath.string());
        loadScene();
    }
    if (m_cliJoin)
        DE_LOG_INFO(LogCategory::Networking, "Editor: CLI join — starting with empty 3D scene");
    if (m_sceneMode == SceneMode::Scene3D)
        applyIbl();

    m_sfxPlace  = audio().loadOrBlip(assets(), "audio/place.wav", 620.0f, 0.09f, 0.4f);
    m_sfxDelete = audio().loadOrBlip(assets(), "audio/delete.wav", 300.0f, 0.12f, 0.4f);
    m_sfxSave   = audio().loadOrBlip(assets(), "audio/ui_click.wav", 1400.0f, 0.06f, 0.35f);
    audio().setMasterVolume(0.8f);

    // Callbacks must exist before Application::applyNetConfig runs -host/-join.
    network().setWantsPawn(false);
    network().setSceneMode(m_sceneMode == SceneMode::Scene2D ? 1u : 0u);
    network().setPlayerName("Editor");
    network().setSpawnCallback(&EditorApp::onNetSpawn, this);
    network().setDespawnCallback(&EditorApp::onNetDespawn, this);
    network().setPeerCallback(&EditorApp::onNetPeer, this);

    DE_LOG_INFO("EditorApp: ready ({} objects)", editorObjectCount());
}

void EditorApp::applyIbl()
{
    if (m_sceneMode != SceneMode::Scene3D)
    {
        m_sceneWorld.ibl.enabled = false;
        m_sceneWorld.iblImageId  = NULL_ASSET;
        return;
    }
    if (!loadAndBakeIbl(renderer(), assets(), m_sceneWorld.ibl, m_sceneWorld.iblImageId))
        DE_LOG_INFO(LogCategory::Render, "Editor: IBL off — using ambient");
}

void EditorApp::updateCamera(float dt)
{
    const uint32_t rw = renderer().width();
    const uint32_t rh = renderer().height();
    if (rh > 0)
    {
        const float aspect = static_cast<float>(rw) / static_cast<float>(rh);
        if (std::fabs(m_camera.GetAspect() - aspect) > 1e-4f)
            m_camera.SetLens(m_camera.GetFovY(), aspect, m_camera.GetNearZ(), m_camera.GetFarZ());
    }

    if (m_sceneMode == SceneMode::Scene2D)
    {
        updateCamera2D(dt);
        return;
    }

    const bool uiMouse = m_imgui.wantCaptureMouse() || m_rml.capturesInput();
    const bool uiKey   = m_imgui.wantCaptureKeyboard() || m_rml.capturesInput() || m_rml.ateCancel();
    if (uiMouse && !input().mouseDown(MouseButton::Right))
    {
        // Still allow pad look
    }
    else if (input().mouseDown(MouseButton::Right))
    {
        m_camera.RotateY(static_cast<float>(input().mouseDeltaX()) * m_lookSpeed);
        m_camera.Pitch(-static_cast<float>(input().mouseDeltaY()) * m_lookSpeed);
    }

    if (!uiKey)
    {
        constexpr float kPadLook = 1.6f;
        if (!input().mouseDown(MouseButton::Right))
        {
            m_camera.RotateY(input().actionAxis("look_x") * kPadLook * dt);
            m_camera.Pitch(-input().actionAxis("look_y") * kPadLook * dt);
        }

        float speed = m_moveSpeed;
        if (input().keyDown(Key::LeftShift) || input().keyDown(Key::RightShift))
            speed *= 2.5f;
        m_camera.Strafe(input().actionAxis("move_x") * speed * dt);
        m_camera.Walk(input().actionAxis("move_z") * speed * dt);
        m_camera.Climb(input().actionAxis("move_y") * speed * dt);
    }
    else if (!m_rml.capturesInput() && !m_rml.ateCancel())
    {
        // Gamepad still moves while typing in ImGui
        constexpr float kPadLook = 1.6f;
        m_camera.RotateY(input().actionAxis("look_x") * kPadLook * dt);
        m_camera.Pitch(-input().actionAxis("look_y") * kPadLook * dt);
        m_camera.Strafe(input().actionAxis("move_x") * m_moveSpeed * dt);
        m_camera.Walk(input().actionAxis("move_z") * m_moveSpeed * dt);
        m_camera.Climb(input().actionAxis("move_y") * m_moveSpeed * dt);
    }

    if (!uiMouse && input().mouseWheel() != 0.0f)
        m_camera.Walk(input().mouseWheel() * (0.2f * m_moveSpeed));
}

void EditorApp::frameCameraOnTerrain()
{
    if (!m_haveTerrain || !m_sceneWorld.terrain.valid())
        return;
    const AABox3f b = m_sceneWorld.terrain.bounds();
    const Vector3f c = b.Center();
    const Vector3f e = b.Extents();
    float span = e.x > e.z ? e.x : e.z;
    if (span < 8.0f)
        span = 8.0f;
    const float lookY = m_sceneWorld.terrainSeaLevel > c.y ? m_sceneWorld.terrainSeaLevel : c.y;
    const Vector3f target(c.x, lookY, c.z);
    const Vector3f pos(c.x, lookY + span * 0.35f, c.z - span * 1.2f);
    m_camera.LookAt(pos, target, Vector3f(0.0f, 1.0f, 0.0f));
}

bool EditorApp::groundHitFromRay(const Ray3f& ray, Vector3f& outPoint) const
{
    if (m_haveTerrain && m_sceneWorld.terrain.valid())
    {
        const Terrain::HeightMap* working = m_sceneWorld.terrain.editableWorking();
        const Collision::RayHit3D hit = (working && working->valid()) ? working->raycast(ray) : m_sceneWorld.terrain.raycast(ray);
        if (!hit.hit)
            return false;
        outPoint = hit.point;
        return true;
    }
    if (std::fabs(ray.Direction.y) < 1e-6f)
        return false;
    const float t = (0.0f - ray.Origin.y) / ray.Direction.y;
    if (t < 0.0f)
        return false;
    outPoint = ray.PointAt(t);
    return true;
}

bool EditorApp::groundHitFromMouse(Vector3f& outPoint)
{
    const Ray3f ray = m_camera.ScreenPointToRay(
        static_cast<float>(input().mouseX()),
        static_cast<float>(input().mouseY()),
        static_cast<float>(renderer().width()),
        static_cast<float>(renderer().height()));
    return groundHitFromRay(ray, outPoint);
}

void EditorApp::onShutdown()
{
    // Join MovieDecode before the device and stopAll. LoadingScreen closes later.
    m_movie.close();
    jobs().shutdown();
    Physics::destroyFoliageCollision(m_sceneWorld.physics, m_sceneWorld.foliageCollision);
    m_sceneWorld.physics.destroy();
    m_sceneWorld.physicsGround = Physics::kNullPhysicsBody;
    m_sceneWorld.terrainCollision.forget();
    network().shutdown();
    m_rml.shutdown(renderer());
    m_imgui.shutdown(renderer());
    m_gpuParticles.destroy(renderer());
    m_play.feedback().splats.destroy(renderer());
    m_particleRenderer.destroy(renderer());
    m_leafRenderer.destroy(renderer());
    cancelFoliageSpawn();
    renderer().waitForGpu();
    m_foliagePipeline.destroy();
    m_grassPipeline.destroy();
    m_placedWater.clear();
    m_editorStreams.clear();
    m_placedWaterRetire.clear();
    m_sceneWorld.water = WaterWorld{};
    m_sceneWorld.terrain.clear();
    m_terrainMaterial    = {};
    m_splat              = {};
    m_haveTerrain        = false;
    m_terrainPipeline    = TerrainPipeline{};
    m_waterRendering.release();
    m_features.release(m_scene, m_frameComposer);
    m_scene.shutdown();
    if (m_propMaterial)
        assets().unload(m_propMaterial->id);
    if (m_groundMaterial)
        assets().unload(m_groundMaterial->id);
    m_propMaterial.reset();
    m_groundMaterial.reset();
    m_texPlatform = Texture2D{};
    m_texCoin     = Texture2D{};
    m_texSpawn    = Texture2D{};
    m_quadMesh    = Mesh{};
    m_grid2D      = LineMesh{};
    m_boxOutline2D = LineMesh{};
    audio().stopAll();
    m_sfxPlace.reset();
    m_sfxDelete.reset();
    m_sfxSave.reset();
    DE_LOG_INFO("EditorApp: shutdown");
}

// Frame capture (render graph Phase 0 baselines). Edit mode only; the preset re-pins the
// fly camera after updateCamera, and onRender skips the tool panels while it runs.
bool EditorApp::captureSceneReady() const
{
    return !m_sceneLoadPending && m_sceneMode == SceneMode::Scene3D && !m_playMode;
}

uint32_t EditorApp::capturePassSequenceFailures() const
{
    return hostPassSequenceFailures();
}

void EditorApp::applyCapturePreset(const CapturePreset& preset, bool firstFrame)
{
    if (firstFrame)
    {
        m_scene.discardTemporalHistory();
        if (preset.anchor != CaptureAnchor::World || preset.underwater)
            DE_LOG_WARN(LogCategory::Render, "Frame capture: Editor ignores anchor and underwater on preset '{}'", preset.name);
        m_vision.camouflage    = preset.camouflage;
        m_vision.nightSightOn  = preset.vision == CaptureVision::NightSight;
        m_vision.infraredOn    = preset.vision == CaptureVision::Infrared;
        m_vision.ultravioletOn = preset.vision == CaptureVision::Ultraviolet;
        m_vision.echoOn        = preset.vision == CaptureVision::Echo;
        m_vision.echoHaveChirp = false;
        m_vision.echoCapture   = m_vision.echoOn;
    }
    if (preset.fovYDegrees > 0.0f)
        m_camera.SetLens(preset.fovYDegrees * (Math::Pi / 180.0f), m_camera.GetAspect(), m_camera.GetNearZ(), m_camera.GetFarZ());
    m_camera.LookAt(Vector3f(preset.eye[0], preset.eye[1], preset.eye[2]), Vector3f(preset.target[0], preset.target[1], preset.target[2]), Vector3f::Y_AXIS);

    const float amount   = preset.visionAmount;
    m_vision.nightSight  = preset.vision == CaptureVision::NightSight ? amount : 0.0f;
    m_vision.infrared    = preset.vision == CaptureVision::Infrared ? amount : 0.0f;
    m_vision.ultraviolet = preset.vision == CaptureVision::Ultraviolet ? amount : 0.0f;
    m_vision.echo        = preset.vision == CaptureVision::Echo ? amount : 0.0f;
    if (preset.vision == CaptureVision::Echo)
        m_vision.echoChirpAge = preset.echoAgeSeconds;
    m_vision.camouflage = preset.camouflage;
}
