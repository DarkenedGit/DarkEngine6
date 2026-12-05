#include "Sandbox2DEditorApp.h"

#include "Sandbox2DGame/Sandbox2DSim.h"

#include "Audio/AudioSystem.h"
#include "Audio/MasterVolumePref.h"
#include "Core/Log.h"
#include "EditorCore/EditorRegistry.h"
#include "EditorUi/EditorFileDialog.h"
#include "Gameplay/Coin.h"
#include "Math/AABox2f.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Render/MeshGen.h"
#include "Scene/EntityInput.h"
#include "Scene/SceneFile.h"
#include "Sprite/SpritePipeline.h"
#include "Ui/ImGuiTheme.h"
#include "Ui/ImGuiWidgets.h"

#include <cmath>
#include <filesystem>
#include <string>

using namespace Dark;
using namespace Math;

namespace
{

    void copyMatrix(float dst[16], const Matrix4f& m)
    {
        m.store(dst);
    }

    SceneObjectData makeObject(const char* archetype, const Vector3f& pos, const Vector3f& scale, float r, float g, float b)
    {
        SceneObjectData object;
        object.archetype = archetype ? archetype : "";
        object.position  = pos;
        object.scale     = scale;
        object.color[0]  = r;
        object.color[1]  = g;
        object.color[2]  = b;
        object.color[3]  = 1.0f;
        return object;
    }

    AABox2f objectBounds(const SceneObjectData& object)
    {
        Vector2f half(0.5f * std::fabs(object.scale.x), 0.5f * std::fabs(object.scale.y));
        if (half.x < 0.2f)
            half.x = 0.2f;
        if (half.y < 0.2f)
            half.y = 0.2f;
        return AABox2f::FromCenterExtents(Vector2f(object.position.x, object.position.y), half);
    }

    void editLooseObject(SceneObjectData& object)
    {
        if (!BeginPropTable("loose"))
            return;
        PropFloat2("Position", &object.position.x, 0.05f);
        PropFloat3("Scale", &object.scale.x, 0.05f);
        PropColor4("Color", object.color);
        EndPropTable();
    }

} // namespace

Sandbox2DEditorApp::Sandbox2DEditorApp(const AppConfig& config)
    : Application(config)
    , m_sim(std::make_unique<Sandbox2DSim>())
    , m_registry(std::make_unique<EditorRegistry>())
{
}

Sandbox2DEditorApp::~Sandbox2DEditorApp() = default;

void Sandbox2DEditorApp::registerActions()
{
    ActionMap& actions = input().actions();
    actions.clear();
    if (!applySandbox2dInputFile(actions))
        DE_LOG_ERROR(LogCategory::Input, "Sandbox2DEditor: sandbox2d input file was not applied");
    if (!applyPlayer2dInputFile(actions))
        DE_LOG_ERROR(LogCategory::Input, "Sandbox2DEditor: player2d input file was not applied");
}

void Sandbox2DEditorApp::newDocument()
{
    m_doc          = SceneFileData{};
    m_doc.version  = kSceneVersion;
    m_doc.name     = "untitled";
    m_doc.mode     = SceneMode::Scene2D;
    m_doc.worldMin = Vector2f(0.0f, 0.0f);
    m_doc.worldMax = Vector2f(96.0f, 22.0f);
    m_doc.objects.push_back(makeObject("core:spawn", Vector3f(3.0f, 3.5f, 0.0f), Vector3f(0.8f, 1.4f, 1.0f), 0.2f, 0.8f, 0.7f));
    m_doc.objects.push_back(makeObject("core:platform", Vector3f(48.0f, 0.7f, 0.0f), Vector3f(96.0f, 1.4f, 1.0f), 0.72f, 0.52f, 0.32f));
    m_doc.objects.push_back(makeObject("core:coin", Vector3f(8.0f, 2.2f, 0.0f), Vector3f(0.5f, 0.5f, 1.0f), 0.95f, 0.8f, 0.25f));
    m_selected = -1;
    m_dragging = false;
}

bool Sandbox2DEditorApp::loadDocument(const std::filesystem::path& path)
{
    std::string   err;
    SceneFileData loaded;
    if (!loadSceneFromJson(path, loaded, &err))
    {
        DE_LOG_WARN("Sandbox2DEditor: load failed — {}", err.empty() ? path.string() : err);
        return false;
    }
    if (loaded.mode != SceneMode::Scene2D)
    {
        DE_LOG_WARN("Sandbox2DEditor: refused '{}' — mode is not 2d", path.string());
        return false;
    }

    stopPlay();
    m_doc      = std::move(loaded);
    m_doc.mode = SceneMode::Scene2D;
    m_path     = path;
    m_selected = -1;
    m_dragging = false;
    if (m_doc.name.empty())
        m_doc.name = path.stem().string();
    return true;
}

bool Sandbox2DEditorApp::saveDocument(const std::filesystem::path& path)
{
    if (path.empty())
        return false;

    m_doc.mode = SceneMode::Scene2D;
    if (m_doc.version <= 0)
        m_doc.version = kSceneVersion;
    m_doc.name = path.stem().string();

    std::string err;
    if (!saveSceneToJson(path, m_doc, &err))
    {
        DE_LOG_ERROR("Sandbox2DEditor: save failed — {}", err.empty() ? path.string() : err);
        return false;
    }
    m_path = path;
    DE_LOG_INFO("Sandbox2DEditor: saved {}", path.string());
    return true;
}

void Sandbox2DEditorApp::startPlay()
{
    if (m_playing || !m_sim)
        return;

    m_doc.mode = SceneMode::Scene2D;
    const bool applied = sandbox2dApplyLevel(*m_sim, world(), network(), pins(), m_doc);
    if (!applied || !sandbox2dCreatePhysics(*m_sim))
    {
        // Apply clears coins and can spawn new ones before it returns false for an empty platform list.
        sandbox2dClearLevel(*m_sim, world(), network(), pins());
        releaseUnreferencedAssets();
        m_playing  = false;
        m_dragging = false;
        if (!applied)
            DE_LOG_WARN("Sandbox2DEditor: play stayed in edit — not a 2D scene or no platforms");
        else
            DE_LOG_ERROR("Sandbox2DEditor: physics init failed");
        return;
    }

    sandbox2dResetPlayer(*m_sim, world(), nullptr, Entity{});
    m_sim->score = 0;
    m_playing    = true;
    m_dragging   = false;
    m_camera.SetPosition(m_sim->player.pos.x, m_sim->player.pos.y + 1.0f);
}

void Sandbox2DEditorApp::stopPlay()
{
    if (!m_playing || !m_sim)
        return;

    // sandbox2dClearLevel takes NetworkSystem&. Tick and reset take a pointer and stay null.
    sandbox2dClearLevel(*m_sim, world(), network(), pins());
    releaseUnreferencedAssets();
    m_playing  = false;
    m_dragging = false;
}

void Sandbox2DEditorApp::updateCamera(float dt)
{
    const float viewW = static_cast<float>(renderer().width());
    const float viewH = static_cast<float>(renderer().height());
    m_camera.SetViewportSize(viewW, viewH);
    if (viewH > 0.0f)
        m_camera.SetAspect(viewW / viewH);

    if (!m_imgui.wantCaptureMouse())
    {
        const float wheel = input().mouseWheel();
        if (wheel != 0.0f)
            m_camera.ZoomBy(wheel > 0.0f ? 1.12f : 1.0f / 1.12f);
    }

    if (m_playing && m_sim)
    {
        const Vector2f target(m_sim->player.pos.x + m_sim->player.facing * 2.4f, m_sim->player.pos.y + 1.1f);
        const float    blend = 1.0f - std::exp(-7.0f * dt);
        Vector2f       cam   = m_camera.GetPosition();
        cam.x += (target.x - cam.x) * blend;
        cam.y += (target.y - cam.y) * blend;

        const float halfW = m_camera.GetVisibleWidth() * 0.5f;
        const float halfH = m_camera.GetVisibleHeight() * 0.5f;
        const float minX  = m_doc.worldMin.x + halfW;
        const float maxX  = m_doc.worldMax.x - halfW;
        const float minY  = m_doc.worldMin.y + halfH * 0.35f;
        const float maxY  = m_doc.worldMax.y - halfH;
        if (minX < maxX)
            cam.x = Clamp(cam.x, minX, maxX);
        if (minY < maxY)
            cam.y = Clamp(cam.y, minY, maxY);
        m_camera.SetPosition(cam);
        return;
    }

    if (!m_imgui.wantCaptureMouse() && input().mouseDown(MouseButton::Right) && viewH > 0.0f)
    {
        const float scale = m_camera.GetVisibleHeight() / viewH;
        m_camera.Move(Vector2f(-static_cast<float>(input().mouseDeltaX()) * scale, static_cast<float>(input().mouseDeltaY()) * scale));
    }
}

void Sandbox2DEditorApp::editViewport()
{
    if (m_playing || m_imgui.wantCaptureMouse())
    {
        m_dragging = false;
        return;
    }

    const float viewW = static_cast<float>(renderer().width());
    const float viewH = static_cast<float>(renderer().height());
    if (viewW < 1.0f || viewH < 1.0f)
        return;

    const Vector2f cursor = m_camera.ScreenToWorld(Vector2f(static_cast<float>(input().mouseX()), static_cast<float>(input().mouseY())), viewW, viewH);
    if (input().mousePressed(MouseButton::Left))
    {
        int   best     = -1;
        float bestArea = 0.0f;
        for (int i = 0; i < static_cast<int>(m_doc.objects.size()); ++i)
        {
            const AABox2f box = objectBounds(m_doc.objects[static_cast<size_t>(i)]);
            if (!box.Contains(cursor))
                continue;
            const float area = box.Area();
            if (best < 0 || area < bestArea)
            {
                best     = i;
                bestArea = area;
            }
        }
        m_selected = best;
        m_dragging = best >= 0;
    }

    if (input().mouseReleased(MouseButton::Left))
        m_dragging = false;

    if (!m_dragging || input().mousePressed(MouseButton::Left) || !input().mouseDown(MouseButton::Left))
        return;
    if (m_selected < 0 || m_selected >= static_cast<int>(m_doc.objects.size()))
        return;

    const float      scale  = m_camera.GetVisibleHeight() / viewH;
    SceneObjectData& object = m_doc.objects[static_cast<size_t>(m_selected)];
    object.position.x += static_cast<float>(input().mouseDeltaX()) * scale;
    object.position.y -= static_cast<float>(input().mouseDeltaY()) * scale;
}

void Sandbox2DEditorApp::drawSprite(
    ID3D12GraphicsCommandList* cmd,
    const Vector2f& pos,
    const Vector2f& size,
    float z,
    float tintR,
    float tintG,
    float tintB,
    float tintA)
{
    if (!cmd || !m_texWhite.valid() || !m_quad.valid())
        return;

    const Matrix4f world = Matrix4f::ScaleMatrixXYZ(size.x, size.y, 1.0f) * Matrix4f::TranslationMatrix(pos.x, pos.y, z);
    const Matrix4f wvp   = world * m_camera.GetViewProj();

    SpriteConstants cb{};
    copyMatrix(cb.worldViewProj, wvp);
    cb.color[0]    = tintR;
    cb.color[1]    = tintG;
    cb.color[2]    = tintB;
    cb.color[3]    = tintA;
    cb.uvScale[0]  = 1.0f;
    cb.uvScale[1]  = 1.0f;
    cb.uvOffset[0] = 0.0f;
    cb.uvOffset[1] = 0.0f;

    m_texWhite.bind(cmd, SpritePipeline::kRootAlbedoSrv);
    m_spritePipe.setConstants(cmd, cb);
    m_quad.draw(cmd);
}

void Sandbox2DEditorApp::drawWorld(ID3D12GraphicsCommandList* cmd)
{
    if (!cmd || !m_spritePipe.isValid())
        return;

    m_spritePipe.bind(cmd);
    if (m_playing && m_sim)
    {
        for (const Sandbox2DPlatform& platform : m_sim->platforms)
        {
            const Vector2f center = platform.box.Center();
            const Vector2f size   = platform.box.Size();
            drawSprite(cmd, center, size, platform.z, 0.72f, 0.52f, 0.32f, 1.0f);
        }
        world().each<CoinComponent>([&](Entity, CoinComponent& coin) {
            if (coin.collected)
                return;
            drawSprite(cmd, coin.pos, Vector2f(0.45f, 0.45f), 1.2f, 0.95f, 0.80f, 0.25f, 1.0f);
        });
        const Vector2f half = m_sim->player.half;
        drawSprite(cmd, m_sim->player.pos, Vector2f(half.x * 2.0f, half.y * 2.0f), 1.0f, 0.20f, 0.80f, 0.70f, 1.0f);
    }
    else
    {
        for (const SceneObjectData& object : m_doc.objects)
        {
            const float sx = std::fabs(object.scale.x);
            const float sy = std::fabs(object.scale.y);
            if (sx < 1.0e-3f || sy < 1.0e-3f)
                continue;
            const float z = object.archetype == "core:platform" ? 2.0f : 1.2f;
            drawSprite(cmd, Vector2f(object.position.x, object.position.y), Vector2f(sx, sy), z, object.color[0], object.color[1], object.color[2], object.color[3]);
        }
    }

    if (!m_linePipe.isValid() || !m_boxOutline.valid())
        return;

    m_linePipe.bind(cmd);
    auto drawBox = [&](const AABox2f& box, float r, float g, float b) {
        if (!box.IsValid())
            return;
        const Vector2f center = box.Center();
        const Vector2f size   = box.Size();
        if (size.x <= 0.0f || size.y <= 0.0f)
            return;
        const Matrix4f world = Matrix4f::ScaleMatrixXYZ(size.x, size.y, 1.0f) * Matrix4f::TranslationMatrix(center.x, center.y, 0.4f);
        const Matrix4f wvp   = world * m_camera.GetViewProj();
        LineFrameConstants lc{};
        copyMatrix(lc.worldViewProj, wvp);
        lc.color[0] = r;
        lc.color[1] = g;
        lc.color[2] = b;
        lc.color[3] = 1.0f;
        m_linePipe.setConstants(cmd, lc);
        m_boxOutline.draw(cmd);
    };

    if (!m_playing)
    {
        const AABox2f bounds(m_doc.worldMin, m_doc.worldMax);
        drawBox(bounds, 0.35f, 0.55f, 0.75f);
        if (m_selected >= 0 && m_selected < static_cast<int>(m_doc.objects.size()))
            drawBox(objectBounds(m_doc.objects[static_cast<size_t>(m_selected)]), 1.0f, 0.85f, 0.2f);
        return;
    }

    if (!m_showCollision || !m_sim)
        return;
    drawBox(AABox2f::FromCenterExtents(m_sim->player.pos, m_sim->player.half), 0.2f, 1.0f, 0.4f);
    for (const Sandbox2DPlatform& platform : m_sim->platforms)
        drawBox(platform.box, 1.0f, 0.85f, 0.2f);
    world().each<CoinComponent>([&](Entity, CoinComponent& coin) {
        if (!coin.collected)
            drawBox(AABox2f::FromCenterExtents(coin.pos, Vector2f(0.28f, 0.28f)), 1.0f, 0.9f, 0.2f);
    });
}

void Sandbox2DEditorApp::drawUi()
{
    beginPassthruDockSpace("Sandbox2DEditor");

    ImGui::Begin("2D Level");
    if (ImGui::Button("New"))
    {
        stopPlay();
        newDocument();
        m_path.clear();
    }
    ImGui::SameLine();
    if (ImGui::Button("Open"))
    {
        const std::filesystem::path suggested = m_path.empty() ? defaultScenePath("level2d.json") : m_path;
        std::filesystem::path       chosen;
        if (pickEditorFile(window().nativeHandle(), false, L"Open Scene", L"Scene (*.json)\0*.json\0All files (*.*)\0*.*\0", L"json", suggested, chosen))
            loadDocument(chosen);
    }
    ImGui::SameLine();
    if (ImGui::Button("Save"))
    {
        const std::filesystem::path suggested = m_path.empty() ? defaultScenePath("untitled.json") : m_path;
        std::filesystem::path       chosen;
        if (pickEditorFile(window().nativeHandle(), true, L"Save Scene", L"Scene (*.json)\0*.json\0All files (*.*)\0*.*\0", L"json", suggested, chosen))
            saveDocument(chosen);
    }
    ImGui::SameLine();
    if (!m_playing)
    {
        if (ImGui::Button("Play"))
            startPlay();
    }
    else if (ImGui::Button("Stop"))
        stopPlay();

    if (m_playing)
        ImGui::BeginDisabled();
    PropFloat2("World min", &m_doc.worldMin.x, 0.1f);
    PropFloat2("World max", &m_doc.worldMax.x, 0.1f);

    const Vector3f dropped(m_camera.GetPosition().x, m_camera.GetPosition().y, 0.0f);
    if (ImGui::Button("Add platform"))
    {
        m_doc.objects.push_back(makeObject("core:platform", dropped, Vector3f(4.0f, 0.6f, 1.0f), 0.72f, 0.52f, 0.32f));
        m_selected = static_cast<int>(m_doc.objects.size()) - 1;
    }
    ImGui::SameLine();
    if (ImGui::Button("Add coin"))
    {
        m_doc.objects.push_back(makeObject("core:coin", dropped, Vector3f(0.5f, 0.5f, 1.0f), 0.95f, 0.8f, 0.25f));
        m_selected = static_cast<int>(m_doc.objects.size()) - 1;
    }
    ImGui::SameLine();
    if (ImGui::Button("Add spawn"))
    {
        m_doc.objects.push_back(makeObject("core:spawn", dropped, Vector3f(0.8f, 1.4f, 1.0f), 0.2f, 0.8f, 0.7f));
        m_selected = static_cast<int>(m_doc.objects.size()) - 1;
    }
    if (m_selected >= 0 && m_selected < static_cast<int>(m_doc.objects.size()) && ImGui::Button("Delete"))
    {
        m_doc.objects.erase(m_doc.objects.begin() + m_selected);
        m_selected = -1;
        m_dragging = false;
    }
    if (m_playing)
        ImGui::EndDisabled();

    for (int i = 0; i < static_cast<int>(m_doc.objects.size()); ++i)
    {
        const SceneObjectData& object = m_doc.objects[static_cast<size_t>(i)];
        ImGui::PushID(i);
        if (ImGui::Selectable(object.archetype.empty() ? "(empty)" : object.archetype.c_str(), m_selected == i))
            m_selected = i;
        ImGui::PopID();
    }

    m_inspectTarget.object = nullptr;
    if (m_selected >= 0 && m_selected < static_cast<int>(m_doc.objects.size()))
    {
        SceneObjectData& object = m_doc.objects[static_cast<size_t>(m_selected)];
        m_inspectTarget.object  = &object;
        if (!m_playing && object.archetype != "core:coin" && object.archetype != "core:platform")
            editLooseObject(object);
    }
    ImGui::End();

    ImGui::Begin("Inspector");
    if (m_registry && m_inspectTarget.object)
    {
        EditorContext ctx;
        ctx.world    = &world();
        ctx.playing  = m_playing;
        ctx.selected = {};
        for (const EditorInspectorDesc& desc : m_registry->inspectors())
        {
            if (!desc.typeName || !desc.draw || m_inspectTarget.object->archetype != desc.typeName)
                continue;
            desc.draw(ctx, Entity{}, desc.user);
            break;
        }
    }
    ImGui::End();

    drawImGuiDecorations();
}

void Sandbox2DEditorApp::onInit()
{
    DE_LOG_INFO("Sandbox2DEditor: init");
    registerActions();
    renderer().setClearColor(0.38f, 0.62f, 0.86f, 1.0f);
    newDocument();

    const std::filesystem::path level = defaultScenePath("level2d.json");
    std::error_code             ec;
    if (!level.empty() && std::filesystem::exists(level, ec) && !ec)
        loadDocument(level);

    if (!m_spritePipe.create(renderer().device()))
    {
        DE_LOG_FATAL("Sandbox2DEditor: SpritePipeline create failed");
        requestQuit();
        return;
    }
    if (!pumpBootFrame())
        return;
    if (!m_linePipe.create(renderer().device()))
    {
        DE_LOG_FATAL("Sandbox2DEditor: LinePipeline create failed");
        requestQuit();
        return;
    }
    if (!pumpBootFrame())
        return;

    MeshData quad;
    if (!CreateQuadXY(quad, 1.0f, 1.0f))
    {
        DE_LOG_FATAL("Sandbox2DEditor: quad mesh failed");
        requestQuit();
        return;
    }
    m_quad = Mesh::Create(renderer(), quad);

    LineMeshData outline;
    if (CreateBoxOutlineXY(outline))
        m_boxOutline = LineMesh::Create(renderer(), outline);
    else
        DE_LOG_ERROR("Sandbox2DEditor: box outline failed");
    if (!m_quad.valid())
    {
        DE_LOG_FATAL("Sandbox2DEditor: quad mesh failed");
        requestQuit();
        return;
    }
    if (!m_texWhite.createSolidColor(renderer(), 255, 255, 255, 255, Dark::Color::TextureUsage::Hud))
    {
        DE_LOG_FATAL("Sandbox2DEditor: white texture failed");
        requestQuit();
        return;
    }

    const float viewW = static_cast<float>(renderer().width());
    const float viewH = static_cast<float>(renderer().height());
    m_camera.SetViewportSize(viewW, viewH);
    m_camera.SetOrthoHeight(12.0f);
    m_camera.SetAspect(viewH > 0.0f ? viewW / viewH : 16.0f / 9.0f);
    m_camera.SetClipPlanes(0.0f, 80.0f);
    m_camera.SetZoom(1.0f);
    m_camera.SetPosition((m_doc.worldMin.x + m_doc.worldMax.x) * 0.5f, (m_doc.worldMin.y + m_doc.worldMax.y) * 0.5f);

    if (!m_imgui.init(window(), renderer(), "sandbox2d_editor_imgui.ini", true, UiAccent::Sandbox2D, false))
    {
        DE_LOG_FATAL("Sandbox2DEditor: ImGui init failed");
        requestQuit();
        return;
    }
    if (!m_registry || !registerSandbox2DInspectors(*m_registry, &m_inspectTarget))
        DE_LOG_ERROR("Sandbox2DEditor: coin and platform inspectors were not registered");

    m_sfxJump  = audio().loadOrBlip(assets(), "audio/jump.wav", 420.0f, 0.14f, 0.5f);
    m_sfxCoin  = audio().loadOrBlip(assets(), "audio/coin.wav", 880.0f, 0.16f, 0.45f);
    m_sfxReset = audio().loadOrBlip(assets(), "audio/whoosh.wav", 180.0f, 0.22f, 0.35f);
    audio().setMasterVolume(loadMasterVolume(0.85f));
}

void Sandbox2DEditorApp::onUpdate(float dt)
{
    if (!m_imgui.wantTextInput() && input().actionPressed("quit"))
    {
        requestQuit();
        return;
    }

    const bool text = m_imgui.wantTextInput();
    if (m_playing && m_sim && !text && input().actionPressed("reset"))
    {
        world().each<CoinComponent>([&](Entity, CoinComponent& coin) { coin.collected = false; });
        m_sim->score = 0;
        sandbox2dResetPlayer(*m_sim, world(), nullptr, Entity{});
        audio().play2D(m_sfxReset, 0.5f);
    }
    if (!text && input().actionPressed("debug"))
        m_showCollision = !m_showCollision;

    Audio::AudioListener listener{};
    listener.position = Vector3f(m_camera.GetPosition().x, m_camera.GetPosition().y, 0.0f);
    listener.forward  = Vector3f(0.0f, 0.0f, 1.0f);
    listener.up       = Vector3f(0.0f, 1.0f, 0.0f);
    audio().setListener(listener);

    if (m_playing && m_sim)
    {
        Sandbox2DTickIn tick;
        if (!text)
        {
            tick.move = input().actionAxis("move");
            tick.jump = input().actionPressed("jump");
        }
        tick.audio     = &audio();
        tick.jumpClip  = m_sfxJump;
        tick.coinClip  = m_sfxCoin;
        tick.resetClip = m_sfxReset;
        tick.network   = nullptr;
        sandbox2dTick(*m_sim, world(), dt, tick);
    }
    else
        editViewport();

    updateCamera(dt);
}

void Sandbox2DEditorApp::onRender()
{
    if (!renderer().beginFrame())
    {
        requestQuit();
        return;
    }

    if (m_imgui.isReady())
        m_imgui.beginFrame();

    drawWorld(renderer().commandList());

    if (m_imgui.isReady())
    {
        if (!frameCaptureActive())
            drawUi();
        m_imgui.render(renderer());
    }
    renderer().endFrame();
}

void Sandbox2DEditorApp::onShutdown()
{
    if (m_playing)
        stopPlay();
    renderer().waitForGpu();
    m_imgui.shutdown(renderer());
    m_texWhite   = Texture2D{};
    m_quad       = Mesh{};
    m_boxOutline = LineMesh{};
    audio().stopAll();
    m_sfxJump.reset();
    m_sfxCoin.reset();
    m_sfxReset.reset();
}
