#include "Sandbox2DEditorApp.h"

#include "Sandbox2DGame/Sandbox2DSim.h"
#include "Sandbox2DGame/Sandbox2DCamera.h"

#include "Audio/AudioSystem.h"
#include "Audio/MasterVolumePref.h"
#include "Core/Log.h"
#include "Core/PathText.h"
#include "EditorCore/EditorRegistry.h"
#include "EditorCore/UndoStack.h"
#include "EditorUi/EditorFileDialog.h"
#include "Gameplay/Coin.h"
#include "Math/AABox2f.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Render/MeshGen.h"
#include "Scene/EntityInput.h"
#include "Scene/SceneFile.h"
#include "Sprite/SpriteAnimator.h"
#include "Sprite/SpritePipeline.h"
#include "Sprite/SpriteSheet.h"
#include "Ui/ImGuiTheme.h"
#include "Ui/ImGuiWidgets.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace Dark;
using namespace Math;

namespace
{

    void copyMatrix(float dst[16], const Matrix4f& m)
    {
        m.store(dst);
    }

    bool createChecker(
        Renderer& renderer,
        Texture2D& out,
        uint8_t r0,
        uint8_t g0,
        uint8_t b0,
        uint8_t r1,
        uint8_t g1,
        uint8_t b1,
        uint32_t size = 32,
        uint32_t cell = 8)
    {
        std::vector<uint8_t> px(static_cast<size_t>(size) * size * 4u);
        for (uint32_t y = 0; y < size; ++y)
        {
            for (uint32_t x = 0; x < size; ++x)
            {
                const bool   alt = ((x / cell) + (y / cell)) & 1u;
                const size_t i   = (static_cast<size_t>(y) * size + x) * 4u;
                px[i + 0]        = alt ? r1 : r0;
                px[i + 1]        = alt ? g1 : g0;
                px[i + 2]        = alt ? b1 : b0;
                px[i + 3]        = 255;
            }
        }
        return out.createFromRGBA(renderer, px.data(), size, size, size * 4u, Dark::Color::TextureUsage::Hud);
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

    constexpr const char* kPlaceDragType = "DE2D_PLACE";

    struct PlaceDragPayload
    {
        char archetype[32]{};
    };

    float snapToStep(float value, float step)
    {
        if (step <= 0.0f)
            return value;
        return std::floor(value / step + 0.5f) * step;
    }

    bool archetypeDefaults(const char* archetype, Vector3f& scale, float color[4])
    {
        if (!archetype)
            return false;
        if (std::strcmp(archetype, "core:platform") == 0)
        {
            scale    = Vector3f(4.0f, 0.6f, 1.0f);
            color[0] = 0.72f;
            color[1] = 0.52f;
            color[2] = 0.32f;
            color[3] = 1.0f;
            return true;
        }
        if (std::strcmp(archetype, "core:coin") == 0)
        {
            scale    = Vector3f(0.5f, 0.5f, 1.0f);
            color[0] = 0.95f;
            color[1] = 0.80f;
            color[2] = 0.25f;
            color[3] = 1.0f;
            return true;
        }
        if (std::strcmp(archetype, "core:spawn") == 0)
        {
            scale    = Vector3f(0.8f, 1.4f, 1.0f);
            color[0] = 0.20f;
            color[1] = 0.80f;
            color[2] = 0.70f;
            color[3] = 1.0f;
            return true;
        }
        return false;
    }

    void addGridLine(LineMeshData& data, float x0, float y0, float x1, float y1, float z)
    {
        const uint32_t base = static_cast<uint32_t>(data.positions.size());
        data.positions.push_back({ x0, y0, z });
        data.positions.push_back({ x1, y1, z });
        data.indices.push_back(base);
        data.indices.push_back(base + 1);
    }

    void buildGridLines(LineMeshData& minor, LineMeshData& major, const Vector2f& worldMin, const Vector2f& worldMax, float step)
    {
        minor = {};
        major = {};
        if (step < 0.1f)
            step = 0.1f;
        if (worldMax.x <= worldMin.x || worldMax.y <= worldMin.y)
            return;

        const float z          = 0.15f;
        const int   majorEvery = 4;
        const float startX     = std::floor(worldMin.x / step) * step;
        const float startY     = std::floor(worldMin.y / step) * step;
        int         lineCount  = 0;
        constexpr int kMaxLines = 2048;

        for (float x = startX; x <= worldMax.x + step * 0.5f && lineCount < kMaxLines; x += step, ++lineCount)
        {
            const int index = static_cast<int>(std::lround(x / step));
            LineMeshData& dest = (index % majorEvery == 0) ? major : minor;
            addGridLine(dest, x, worldMin.y, x, worldMax.y, z);
        }
        for (float y = startY; y <= worldMax.y + step * 0.5f && lineCount < kMaxLines; y += step, ++lineCount)
        {
            const int index = static_cast<int>(std::lround(y / step));
            LineMeshData& dest = (index % majorEvery == 0) ? major : minor;
            addGridLine(dest, worldMin.x, y, worldMax.x, y, z);
        }
    }

    bool sameFloat(float a, float b)
    {
        return a == b;
    }

    bool sameVec2(const Vector2f& a, const Vector2f& b)
    {
        return sameFloat(a.x, b.x) && sameFloat(a.y, b.y);
    }

    bool sameVec3(const Vector3f& a, const Vector3f& b)
    {
        return sameFloat(a.x, b.x) && sameFloat(a.y, b.y) && sameFloat(a.z, b.z);
    }

    bool sameObject(const SceneObjectData& a, const SceneObjectData& b)
    {
        if (a.archetype != b.archetype || a.overridesJson != b.overridesJson)
            return false;
        if (!sameVec3(a.position, b.position) || !sameVec3(a.scale, b.scale))
            return false;
        if (!sameFloat(a.rotation.w, b.rotation.w) || !sameFloat(a.rotation.x, b.rotation.x) || !sameFloat(a.rotation.y, b.rotation.y)
            || !sameFloat(a.rotation.z, b.rotation.z))
            return false;
        for (int i = 0; i < 4; ++i)
        {
            if (!sameFloat(a.color[i], b.color[i]))
                return false;
        }
        return true;
    }

    bool sameDocument(const SceneFileData& a, const SceneFileData& b)
    {
        if (!sameVec2(a.worldMin, b.worldMin) || !sameVec2(a.worldMax, b.worldMax))
            return false;
        if (a.scroll.mode != b.scroll.mode || a.scroll.axis != b.scroll.axis || !sameFloat(a.scroll.direction, b.scroll.direction)
            || !sameFloat(a.scroll.speed, b.scroll.speed))
            return false;
        if (a.objects.size() != b.objects.size())
            return false;
        for (size_t i = 0; i < a.objects.size(); ++i)
        {
            if (!sameObject(a.objects[i], b.objects[i]))
                return false;
        }
        return true;
    }

    const char* gestureLabel(const SceneFileData& before, const SceneFileData& after)
    {
        if (after.objects.size() > before.objects.size())
            return "Place";
        if (after.objects.size() < before.objects.size())
            return "Delete";
        if (!sameVec2(before.worldMin, after.worldMin) || !sameVec2(before.worldMax, after.worldMax))
            return "World Bounds";
        if (before.scroll.mode != after.scroll.mode || before.scroll.axis != after.scroll.axis || !sameFloat(before.scroll.direction, after.scroll.direction)
            || !sameFloat(before.scroll.speed, after.scroll.speed))
            return "Scroll";
        return "Edit";
    }

    class SceneSnapshotCommand final : public EditorCommand
    {
    public:
        SceneSnapshotCommand(SceneFileData* doc, int* selected, SceneFileData before, SceneFileData after, int selectedBefore, int selectedAfter, const char* label)
            : m_doc(doc)
            , m_selected(selected)
            , m_before(std::move(before))
            , m_after(std::move(after))
            , m_selectedBefore(selectedBefore)
            , m_selectedAfter(selectedAfter)
            , m_label(label ? label : "Edit")
        {
        }

        bool undo() override
        {
            return apply(m_before, m_selectedBefore);
        }

        bool redo() override
        {
            return apply(m_after, m_selectedAfter);
        }

        const char* label() const override
        {
            return m_label;
        }

    private:
        bool apply(const SceneFileData& doc, int selected)
        {
            if (!m_doc)
                return false;
            *m_doc = doc;
            if (m_selected)
                *m_selected = selected;
            return true;
        }

        SceneFileData* m_doc      = nullptr;
        int*           m_selected = nullptr;
        SceneFileData  m_before;
        SceneFileData  m_after;
        int            m_selectedBefore = -1;
        int            m_selectedAfter  = -1;
        const char*    m_label          = "Edit";
    };

    void beginPlaceDrag(const char* archetype, const char* label)
    {
        if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
            return;
        PlaceDragPayload payload{};
        if (archetype)
        {
            const size_t n = std::strlen(archetype);
            const size_t copy = n < sizeof(payload.archetype) - 1 ? n : sizeof(payload.archetype) - 1;
            std::memcpy(payload.archetype, archetype, copy);
        }
        ImGui::SetDragDropPayload(kPlaceDragType, &payload, sizeof(payload));
        ImGui::TextUnformatted(label ? label : payload.archetype);
        ImGui::EndDragDropSource();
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
    clearHistory();
}

bool Sandbox2DEditorApp::loadDocument(const std::filesystem::path& path)
{
    std::string   err;
    SceneFileData loaded;
    if (!loadSceneFromJson(path, loaded, &err))
    {
        DE_LOG_WARN("Sandbox2DEditor: load failed — {}", err.empty() ? pathUtf8(path) : err);
        return false;
    }
    if (loaded.mode != SceneMode::Scene2D)
    {
        DE_LOG_WARN("Sandbox2DEditor: refused '{}' — mode is not 2d", pathUtf8(path));
        return false;
    }

    stopPlay();
    m_doc      = std::move(loaded);
    m_doc.mode = SceneMode::Scene2D;
    m_path     = path;
    m_selected = -1;
    m_dragging = false;
    clearHistory();
    if (m_doc.name.empty())
        m_doc.name = pathUtf8(path.stem());
    return true;
}

bool Sandbox2DEditorApp::saveDocument(const std::filesystem::path& path)
{
    if (path.empty())
        return false;

    m_doc.mode = SceneMode::Scene2D;
    if (m_doc.version <= 0)
        m_doc.version = kSceneVersion;
    m_doc.name = pathUtf8(path.stem());

    std::string err;
    if (!saveSceneToJson(path, m_doc, &err))
    {
        DE_LOG_ERROR("Sandbox2DEditor: save failed — {}", err.empty() ? pathUtf8(path) : err);
        return false;
    }
    m_path = path;
    DE_LOG_INFO("Sandbox2DEditor: saved {}", pathUtf8(path));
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
    cancelGesture();
    m_playerAnim.play("idle", true);

    m_editCamPos         = m_camera.GetPosition();
    m_editCamZoom        = m_camera.GetZoom();
    m_editCamOrthoHeight = m_camera.GetOrthoHeight();
    m_editCamSaved       = true;
    m_camera.SetOrthoHeight(12.0f);
    m_camera.SetZoom(1.0f);
    if (scene2dForwardScroll(m_sim->scroll))
    {
        Vector2f cam{};
        sandbox2dBeginForwardCamera(cam, m_scrollAxisPos, m_sim->player.pos, m_sim->scroll, m_camera.GetVisibleWidth(), m_camera.GetVisibleHeight(),
                                    m_doc.worldMin, m_doc.worldMax);
        m_camera.SetPosition(cam);
    }
    else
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
    m_playerAnim.play("idle", true);
    if (m_editCamSaved)
    {
        m_camera.SetOrthoHeight(m_editCamOrthoHeight);
        m_camera.SetZoom(m_editCamZoom);
        m_camera.SetPosition(m_editCamPos);
        m_editCamSaved = false;
    }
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
        const float halfW = m_camera.GetVisibleWidth() * 0.5f;
        const float halfH = m_camera.GetVisibleHeight() * 0.5f;
        Vector2f    cam   = m_camera.GetPosition();
        if (scene2dForwardScroll(m_sim->scroll))
            cam = sandbox2dStepForwardCamera(cam, m_scrollAxisPos, m_sim->player.pos, dt, m_sim->scroll, halfW, halfH, m_doc.worldMin, m_doc.worldMax);
        else
            cam = sandbox2dFollowCamera(cam, m_sim->player.pos, m_sim->player.facing, dt, halfW, halfH, m_doc.worldMin, m_doc.worldMax);
        m_camera.SetPosition(cam);
        sandbox2dKeepPlayerInView(*m_sim, world(), nullptr, Entity{}, cam, halfW, halfH);
        return;
    }

    if (!m_imgui.wantCaptureMouse() && input().mouseDown(MouseButton::Right) && viewH > 0.0f)
    {
        const float scale = m_camera.GetVisibleHeight() / viewH;
        // Grab-pan: the scene follows the cursor. mouseDeltaY is already Y-up.
        m_camera.Move(Vector2f(-static_cast<float>(input().mouseDeltaX()) * scale, -static_cast<float>(input().mouseDeltaY()) * scale));
    }
}

void Sandbox2DEditorApp::editViewport()
{
    if (m_playing || m_imgui.wantCaptureMouse())
    {
        if (m_dragging)
            commitGesture("Move");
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
        if (m_dragging)
            beginGesture();
    }

    if (input().mouseReleased(MouseButton::Left))
    {
        if (m_dragging)
            commitGesture("Move");
        m_dragging = false;
    }

    if (!m_dragging || input().mousePressed(MouseButton::Left) || !input().mouseDown(MouseButton::Left))
        return;
    if (m_selected < 0 || m_selected >= static_cast<int>(m_doc.objects.size()))
        return;

    const float      scale  = m_camera.GetVisibleHeight() / viewH;
    SceneObjectData& object = m_doc.objects[static_cast<size_t>(m_selected)];
    // mouseDeltaY is already Y-up: Input inverts Windows screen Y so mouse-up is positive.
    object.position.x += static_cast<float>(input().mouseDeltaX()) * scale;
    object.position.y += static_cast<float>(input().mouseDeltaY()) * scale;
    if (m_snapToGrid)
    {
        const Vector2f snapped = snapWorld(Vector2f(object.position.x, object.position.y));
        object.position.x      = snapped.x;
        object.position.y      = snapped.y;
    }
}

Vector2f Sandbox2DEditorApp::cursorWorld()
{
    const float viewW = static_cast<float>(renderer().width());
    const float viewH = static_cast<float>(renderer().height());
    return m_camera.ScreenToWorld(Vector2f(static_cast<float>(input().mouseX()), static_cast<float>(input().mouseY())), viewW, viewH);
}

Vector2f Sandbox2DEditorApp::snapWorld(const Vector2f& pos) const
{
    if (!m_snapToGrid)
        return pos;
    return Vector2f(snapToStep(pos.x, m_gridSize), snapToStep(pos.y, m_gridSize));
}

void Sandbox2DEditorApp::beginGesture()
{
    if (m_gestureOpen)
        return;
    m_gestureBefore   = m_doc;
    m_gestureSelected = m_selected;
    m_gestureOpen     = true;
}

void Sandbox2DEditorApp::commitGesture(const char* label)
{
    if (!m_gestureOpen)
        return;
    m_gestureOpen = false;
    if (sameDocument(m_gestureBefore, m_doc))
        return;
    m_undo.push(std::make_unique<SceneSnapshotCommand>(
        &m_doc, &m_selected, m_gestureBefore, m_doc, m_gestureSelected, m_selected, label ? label : gestureLabel(m_gestureBefore, m_doc)));
}

void Sandbox2DEditorApp::cancelGesture()
{
    m_gestureOpen = false;
}

void Sandbox2DEditorApp::clampSelection()
{
    if (m_selected >= static_cast<int>(m_doc.objects.size()))
        m_selected = static_cast<int>(m_doc.objects.size()) - 1;
    if (m_selected < -1)
        m_selected = -1;
}

void Sandbox2DEditorApp::clearHistory()
{
    cancelGesture();
    m_undo.clear();
}

bool Sandbox2DEditorApp::undoEdit()
{
    if (m_playing)
        return false;
    commitGesture(gestureLabel(m_gestureBefore, m_doc));
    if (!m_undo.undo())
        return false;
    clampSelection();
    rebuildGridIfNeeded();
    cancelGesture();
    beginGesture();
    return true;
}

bool Sandbox2DEditorApp::redoEdit()
{
    if (m_playing)
        return false;
    commitGesture(gestureLabel(m_gestureBefore, m_doc));
    if (!m_undo.redo())
        return false;
    clampSelection();
    rebuildGridIfNeeded();
    cancelGesture();
    beginGesture();
    return true;
}

bool Sandbox2DEditorApp::viewportDropAllowed() const
{
    const ImGuiWindow* hovered = ImGui::GetCurrentContext() ? ImGui::GetCurrentContext()->HoveredWindow : nullptr;
    if (!hovered)
        return true;
    const ImGuiWindowFlags skip = ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground;
    return (hovered->Flags & skip) != 0;
}

bool Sandbox2DEditorApp::placeArchetype(const char* archetype, const Vector2f& worldPos)
{
    Vector3f scale{};
    float    color[4]{};
    if (!archetypeDefaults(archetype, scale, color))
        return false;

    const Vector2f pos = snapWorld(worldPos);
    m_doc.objects.push_back(makeObject(archetype, Vector3f(pos.x, pos.y, 0.0f), scale, color[0], color[1], color[2]));
    m_selected = static_cast<int>(m_doc.objects.size()) - 1;
    m_dragging = false;
    return true;
}

void Sandbox2DEditorApp::rebuildGridIfNeeded()
{
    if (m_gridSize < 0.1f)
        m_gridSize = 0.1f;
    const bool same = m_gridMinor.valid() && m_gridBuiltSize == m_gridSize && m_gridBuiltMin.x == m_doc.worldMin.x && m_gridBuiltMin.y == m_doc.worldMin.y
        && m_gridBuiltMax.x == m_doc.worldMax.x && m_gridBuiltMax.y == m_doc.worldMax.y;
    if (same)
        return;

    if (m_gridMinor.valid())
        m_gridMinor.deferRelease(renderer());
    if (m_gridMajor.valid())
        m_gridMajor.deferRelease(renderer());

    LineMeshData minor;
    LineMeshData major;
    buildGridLines(minor, major, m_doc.worldMin, m_doc.worldMax, m_gridSize);
    if (!minor.positions.empty())
        m_gridMinor = LineMesh::Create(renderer(), minor);
    if (!major.positions.empty())
        m_gridMajor = LineMesh::Create(renderer(), major);

    m_gridBuiltSize = m_gridSize;
    m_gridBuiltMin  = m_doc.worldMin;
    m_gridBuiltMax  = m_doc.worldMax;
}

bool Sandbox2DEditorApp::loadEditorSprites()
{
    std::vector<SpriteClip> clips;
    if (loadSpriteSetFromJson(renderer(), assets(), "sprites/player.json", m_playerSheets, clips))
    {
        DE_LOG_INFO("Sandbox2DEditor: imported {} player clip textures", m_playerSheets.size());
        m_playerAnim.setSheet(nullptr);
        m_playerAnim.clearClips();
        for (size_t i = 0; i < clips.size(); ++i)
        {
            const SpriteSheet* sheet = (i < m_playerSheets.size() && m_playerSheets[i].valid()) ? &m_playerSheets[i] : nullptr;
            m_playerAnim.addClip(clips[i], sheet);
        }
    }
    else if (m_playerSheet.createProceduralHero(renderer()))
    {
        clips = defaultHeroClips();
        m_playerAnim.setSheet(&m_playerSheet);
        m_playerAnim.clearClips();
        for (const SpriteClip& clip : clips)
            m_playerAnim.addClip(clip);
        DE_LOG_INFO("Sandbox2DEditor: using procedural hero flipbook");
    }
    else
        DE_LOG_ERROR("Sandbox2DEditor: player sprite sheet failed");
    m_playerAnim.play("idle", true);

    if (!createChecker(renderer(), m_texPlatform, 118, 86, 52, 92, 66, 40)
        || !m_texCoin.createSolidColor(renderer(), 236, 196, 64, 255, Dark::Color::TextureUsage::Hud)
        || !createChecker(renderer(), m_texHillFar, 62, 92, 128, 54, 80, 116, 32, 16)
        || !createChecker(renderer(), m_texHillMid, 72, 122, 78, 58, 102, 64, 32, 16))
    {
        DE_LOG_ERROR("Sandbox2DEditor: platform, coin, or hill textures failed");
        return false;
    }
    return true;
}

void Sandbox2DEditorApp::drawSprite(
    ID3D12GraphicsCommandList* cmd,
    const Texture2D& texture,
    const Vector2f& pos,
    const Vector2f& size,
    float z,
    float tintR,
    float tintG,
    float tintB,
    float tintA,
    float uvScaleX,
    float uvScaleY,
    float flipX,
    float uvOffX,
    float uvOffY)
{
    if (!cmd || !texture.valid() || !m_quad.valid())
        return;

    const float    sx    = size.x * flipX;
    const Matrix4f world = Matrix4f::ScaleMatrixXYZ(sx, size.y, 1.0f) * Matrix4f::TranslationMatrix(pos.x, pos.y, z);
    const Matrix4f wvp   = world * m_camera.GetViewProj();

    SpriteConstants cb{};
    copyMatrix(cb.worldViewProj, wvp);
    cb.color[0]    = tintR;
    cb.color[1]    = tintG;
    cb.color[2]    = tintB;
    cb.color[3]    = tintA;
    cb.uvScale[0]  = uvScaleX;
    cb.uvScale[1]  = uvScaleY;
    cb.uvOffset[0] = uvOffX;
    cb.uvOffset[1] = uvOffY;

    texture.bind(cmd, SpritePipeline::kRootAlbedoSrv);
    m_spritePipe.setConstants(cmd, cb);
    m_quad.draw(cmd);
}

void Sandbox2DEditorApp::drawPawnSprite(ID3D12GraphicsCommandList* cmd, const Vector2f& pos, float facing, float alpha)
{
    const Texture2D* playerTex = m_playerAnim.currentTexture();
    if (!playerTex)
        return;

    const SpriteUvRect uv    = m_playerAnim.currentUv();
    const SpriteSheet* sheet = m_playerAnim.currentSheet();
    const float        fw    = (sheet && sheet->frameWidth() > 0) ? static_cast<float>(sheet->frameWidth()) : 32.0f;
    const float        fh    = (sheet && sheet->frameHeight() > 0) ? static_cast<float>(sheet->frameHeight()) : 32.0f;
    constexpr float    kSpriteHeight = 1.50f;
    const Vector2f     half          = (m_playing && m_sim) ? m_sim->player.half : Vector2f(0.38f, 0.68f);
    const Vector2f     playerSize(kSpriteHeight * (fw / fh), kSpriteHeight);
    const Vector2f     spritePos(pos.x, pos.y - half.y + kSpriteHeight * 0.5f);
    drawSprite(cmd, *playerTex, spritePos, playerSize, 1.0f, 1.0f, 1.0f, 1.0f, alpha, uv.du, uv.dv, facing, uv.u, uv.v);
}

void Sandbox2DEditorApp::drawSceneObject(ID3D12GraphicsCommandList* cmd, const SceneObjectData& object, float alpha)
{
    const float sx = std::fabs(object.scale.x);
    const float sy = std::fabs(object.scale.y);
    if (sx < 1.0e-3f || sy < 1.0e-3f)
        return;

    const Vector2f pos(object.position.x, object.position.y);
    const float    tintA = object.color[3] * alpha;
    if (object.archetype == "core:platform" && m_texPlatform.valid())
    {
        drawSprite(cmd, m_texPlatform, pos, Vector2f(sx, sy), 2.0f, 1.0f, 1.0f, 1.0f, tintA, sx, sy);
        return;
    }
    if (object.archetype == "core:coin" && m_texCoin.valid())
    {
        drawSprite(cmd, m_texCoin, pos, Vector2f(0.45f, 0.45f), 1.2f, 1.0f, 1.0f, 1.0f, tintA);
        return;
    }
    if (object.archetype == "core:spawn" && m_playerAnim.currentTexture())
    {
        drawPawnSprite(cmd, pos, 1.0f, tintA);
        return;
    }

    const float z = object.archetype == "core:platform" ? 2.0f : 1.2f;
    drawSprite(cmd, m_texWhite, pos, Vector2f(sx, sy), z, object.color[0], object.color[1], object.color[2], tintA);
}

void Sandbox2DEditorApp::updatePlayerAnim(float dt)
{
    if (!m_playing || !m_sim)
    {
        m_playerAnim.play("idle", false);
        m_playerAnim.update(dt);
        return;
    }

    const char* clip = "idle";
    if (scene2dForwardScroll(m_sim->scroll))
    {
        if (std::fabs(m_sim->player.vel.x) > 0.45f || std::fabs(m_sim->player.vel.y) > 0.45f)
            clip = "run";
    }
    else if (!m_sim->player.grounded)
        clip = "jump";
    else if (std::fabs(m_sim->player.vel.x) > 0.45f)
        clip = "run";

    const bool restartJump = (!m_sim->player.grounded && m_sim->player.wasGrounded);
    m_playerAnim.play(clip, restartJump);
    m_playerAnim.update(dt);
    m_sim->player.wasGrounded = m_sim->player.grounded;
}

void Sandbox2DEditorApp::drawWorld(ID3D12GraphicsCommandList* cmd)
{
    if (!cmd || !m_spritePipe.isValid())
        return;

    if (!m_playing && m_showGrid && m_linePipe.isValid())
    {
        m_linePipe.bind(cmd);
        const Matrix4f wvp = m_camera.GetViewProj();
        LineFrameConstants lc{};
        copyMatrix(lc.worldViewProj, wvp);
        if (m_gridMinor.valid())
        {
            lc.color[0] = 0.28f;
            lc.color[1] = 0.42f;
            lc.color[2] = 0.55f;
            lc.color[3] = 1.0f;
            m_linePipe.setConstants(cmd, lc);
            m_gridMinor.draw(cmd);
        }
        if (m_gridMajor.valid())
        {
            lc.color[0] = 0.16f;
            lc.color[1] = 0.28f;
            lc.color[2] = 0.40f;
            lc.color[3] = 1.0f;
            m_linePipe.setConstants(cmd, lc);
            m_gridMajor.draw(cmd);
        }
    }

    m_spritePipe.bind(cmd);
    const Vector2f cam = m_camera.GetPosition();
    if (m_texHillFar.valid() && m_texHillMid.valid())
    {
        const Scene2DScrollDesc& scroll   = m_playing && m_sim ? m_sim->scroll : m_doc.scroll;
        const bool               vertical = scene2dForwardScroll(scroll) && scroll.axis == Scene2DScrollAxis::Y;
        const float              farSlide = vertical ? cam.y * 0.12f : cam.x * 0.12f;
        const float              midSlide = vertical ? cam.y * 0.35f : cam.x * 0.35f;
        const float              farY     = vertical ? cam.y : 4.0f;
        const float              midY     = vertical ? cam.y - 1.6f : 2.4f;
        drawSprite(cmd, m_texHillFar, Vector2f(vertical ? cam.x : farSlide + 20.0f, vertical ? farSlide + 20.0f : farY), Vector2f(70.0f, 10.0f), 40.0f, 1.0f, 1.0f,
                   1.0f, 1.0f, 8.0f, 1.4f);
        drawSprite(cmd, m_texHillFar, Vector2f(vertical ? cam.x + 4.0f : farSlide + 70.0f, vertical ? farSlide + 70.0f : 3.2f), Vector2f(50.0f, 8.0f), 39.0f, 1.0f,
                   1.0f, 1.0f, 1.0f, 6.0f, 1.2f);
        drawSprite(cmd, m_texHillMid, Vector2f(vertical ? cam.x - 2.0f : midSlide + 12.0f, vertical ? midSlide + 12.0f : midY), Vector2f(36.0f, 6.0f), 25.0f, 1.0f,
                   1.0f, 1.0f, 1.0f, 5.0f, 1.0f);
        drawSprite(cmd, m_texHillMid, Vector2f(vertical ? cam.x + 3.0f : midSlide + 48.0f, vertical ? midSlide + 48.0f : 2.0f), Vector2f(40.0f, 5.2f), 24.0f, 1.0f,
                   1.0f, 1.0f, 1.0f, 5.5f, 0.9f);
    }
    if (!m_playing && m_placePreview[0])
    {
        Vector3f scale{};
        float    color[4]{};
        if (archetypeDefaults(m_placePreview, scale, color))
        {
            const Vector2f pos = snapWorld(cursorWorld());
            SceneObjectData preview = makeObject(m_placePreview, Vector3f(pos.x, pos.y, 0.0f), scale, color[0], color[1], color[2]);
            drawSceneObject(cmd, preview, 0.45f);
        }
    }
    if (m_playing && m_sim)
    {
        for (const Sandbox2DPlatform& platform : m_sim->platforms)
        {
            const Vector2f center = platform.box.Center();
            const Vector2f size   = platform.box.Size();
            if (m_texPlatform.valid())
                drawSprite(cmd, m_texPlatform, center, size, platform.z, 1.0f, 1.0f, 1.0f, 1.0f, size.x, size.y);
            else
                drawSprite(cmd, m_texWhite, center, size, platform.z, 0.72f, 0.52f, 0.32f, 1.0f);
        }
        world().each<CoinComponent>([&](Entity, CoinComponent& coin) {
            if (coin.collected)
                return;
            if (m_texCoin.valid())
                drawSprite(cmd, m_texCoin, coin.pos, Vector2f(0.45f, 0.45f), 1.2f, 1.0f, 1.0f, 1.0f, 1.0f);
            else
                drawSprite(cmd, m_texWhite, coin.pos, Vector2f(0.45f, 0.45f), 1.2f, 0.95f, 0.80f, 0.25f, 1.0f);
        });
        if (m_playerAnim.currentTexture())
            drawPawnSprite(cmd, m_sim->player.pos, m_sim->player.facing);
        else
        {
            const Vector2f half = m_sim->player.half;
            drawSprite(cmd, m_texWhite, m_sim->player.pos, Vector2f(half.x * 2.0f, half.y * 2.0f), 1.0f, 0.20f, 0.80f, 0.70f, 1.0f);
        }
    }
    else
    {
        for (const SceneObjectData& object : m_doc.objects)
            drawSceneObject(cmd, object);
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
    if (!m_gestureOpen)
        beginGesture();

    ImGui::Begin("2D Level");
    const bool undoDisabled = m_playing || !m_undo.canUndo();
    const bool redoDisabled = m_playing || !m_undo.canRedo();
    if (undoDisabled)
        ImGui::BeginDisabled();
    if (ImGui::Button("Undo"))
        undoEdit();
    if (undoDisabled)
        ImGui::EndDisabled();
    ImGui::SameLine();
    if (redoDisabled)
        ImGui::BeginDisabled();
    if (ImGui::Button("Redo"))
        redoEdit();
    if (redoDisabled)
        ImGui::EndDisabled();
    ImGui::SameLine();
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
    {
        const char* modes[] = { "Follow", "Forward" };
        int         mode    = m_doc.scroll.mode == Scene2DScrollMode::Forward ? 1 : 0;
        if (PropCombo("Camera", &mode, modes, 2))
            m_doc.scroll.mode = mode == 1 ? Scene2DScrollMode::Forward : Scene2DScrollMode::Follow;
        if (m_doc.scroll.mode == Scene2DScrollMode::Forward)
        {
            const char* axes[] = { "X", "Y" };
            int         axis   = m_doc.scroll.axis == Scene2DScrollAxis::X ? 0 : 1;
            if (PropCombo("Scroll axis", &axis, axes, 2))
                m_doc.scroll.axis = axis == 0 ? Scene2DScrollAxis::X : Scene2DScrollAxis::Y;
            const char* dirs[] = { "Negative", "Positive" };
            int         dir    = m_doc.scroll.direction < 0.0f ? 0 : 1;
            if (PropCombo("Scroll dir", &dir, dirs, 2))
                m_doc.scroll.direction = dir == 0 ? -1.0f : 1.0f;
            PropFloat("Scroll speed", &m_doc.scroll.speed, 0.05f, 0.1f, 40.0f, "%.2f");
        }
    }
    PropCheckbox("Show grid", &m_showGrid);
    PropFloat("Grid size", &m_gridSize, 0.05f, 0.1f, 16.0f, "%.2f");
    PropCheckbox("Snap to grid", &m_snapToGrid);
    ImGui::TextWrapped("Drag Platform, Coin, or Spawn onto the level. Drag an object in the view to move it. Forward camera auto-scrolls; WASD flies.");

    const Vector2f dropped = snapWorld(Vector2f(m_camera.GetPosition().x, m_camera.GetPosition().y));
    if (ImGui::Button("Add platform"))
        placeArchetype("core:platform", dropped);
    beginPlaceDrag("core:platform", "Platform");
    ImGui::SameLine();
    if (ImGui::Button("Add coin"))
        placeArchetype("core:coin", dropped);
    beginPlaceDrag("core:coin", "Coin");
    ImGui::SameLine();
    if (ImGui::Button("Add spawn"))
        placeArchetype("core:spawn", dropped);
    beginPlaceDrag("core:spawn", "Spawn");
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
        if (!m_playing && object.archetype != "core:coin" && object.archetype != "core:platform" && BeginPropTable("loose"))
        {
            PropFloat2("Position", &object.position.x, 0.05f);
            PropFloat3("Scale", &object.scale.x, 0.05f);
            PropColor4("Color", object.color);
            EndPropTable();
        }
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

    drawPlaceDropTarget();
    if (!m_playing && !m_dragging && !ImGui::IsAnyItemActive())
        commitGesture(gestureLabel(m_gestureBefore, m_doc));
    drawImGuiDecorations();
}

void Sandbox2DEditorApp::updatePlacePreview()
{
    m_placePreview[0] = '\0';
    if (m_playing || !m_imgui.isReady())
        return;

    const ImGuiPayload* payload = ImGui::GetDragDropPayload();
    if (!payload || !payload->IsDataType(kPlaceDragType) || payload->DataSize != sizeof(PlaceDragPayload))
        return;

    const auto* drag = static_cast<const PlaceDragPayload*>(payload->Data);
    if (!drag->archetype[0])
        return;

    const size_t n    = std::strlen(drag->archetype);
    const size_t copy = n < sizeof(m_placePreview) - 1 ? n : sizeof(m_placePreview) - 1;
    std::memcpy(m_placePreview, drag->archetype, copy);
    m_placePreview[copy] = '\0';
}

void Sandbox2DEditorApp::drawPlaceDropTarget()
{
    updatePlacePreview();
    if (!m_placePreview[0])
        return;
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !viewportDropAllowed())
        return;

    beginGesture();
    placeArchetype(m_placePreview, cursorWorld());
    commitGesture("Place");
    m_placePreview[0] = '\0';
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
    if (!loadEditorSprites())
        DE_LOG_WARN("Sandbox2DEditor: some level sprites failed to load; missing objects fall back to boxes");

    const float viewW = static_cast<float>(renderer().width());
    const float viewH = static_cast<float>(renderer().height());
    m_camera.SetViewportSize(viewW, viewH);
    m_camera.SetOrthoHeight(12.0f);
    m_camera.SetAspect(viewH > 0.0f ? viewW / viewH : 16.0f / 9.0f);
    m_camera.SetClipPlanes(0.0f, 80.0f);
    m_camera.SetZoom(1.0f);
    m_camera.SetPosition((m_doc.worldMin.x + m_doc.worldMax.x) * 0.5f, (m_doc.worldMin.y + m_doc.worldMax.y) * 0.5f);
    rebuildGridIfNeeded();

    // Docking is on, and viewports let undocked panels leave the main window.
    if (!m_imgui.init(window(), renderer(), "sandbox2d_editor_imgui.ini", true, UiAccent::Sandbox2D, true))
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
        if (m_playing)
        {
            stopPlay();
            return;
        }
        requestQuit();
        return;
    }

    const bool text = m_imgui.wantTextInput();
    if (!m_playing && !text && (input().keyDown(Key::LeftControl) || input().keyDown(Key::RightControl)))
    {
        const bool shift = input().keyDown(Key::LeftShift) || input().keyDown(Key::RightShift);
        if (input().keyPressed(Key::Z))
        {
            if (shift)
                redoEdit();
            else
                undoEdit();
        }
        if (input().keyPressed(Key::Y))
            redoEdit();
    }
    if (m_playing && m_sim && !text && input().actionPressed("reset"))
    {
        world().each<CoinComponent>([&](Entity, CoinComponent& coin) { coin.collected = false; });
        m_sim->score = 0;
        sandbox2dResetPlayer(*m_sim, world(), nullptr, Entity{});
        if (scene2dForwardScroll(m_sim->scroll))
        {
            Vector2f cam{};
            sandbox2dBeginForwardCamera(cam, m_scrollAxisPos, m_sim->player.pos, m_sim->scroll, m_camera.GetVisibleWidth(), m_camera.GetVisibleHeight(),
                                        m_doc.worldMin, m_doc.worldMax);
            m_camera.SetPosition(cam);
        }
        m_playerAnim.play("idle", true);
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
            tick.move  = input().actionAxis("move");
            tick.moveY = scene2dForwardScroll(m_sim->scroll) ? input().actionAxis("moveY") : 0.0f;
            tick.jump  = scene2dForwardScroll(m_sim->scroll) ? false : input().actionPressed("jump");
        }
        tick.audio     = &audio();
        tick.jumpClip  = m_sfxJump;
        tick.coinClip  = m_sfxCoin;
        tick.resetClip = m_sfxReset;
        tick.network   = nullptr;
        sandbox2dTick(*m_sim, world(), dt, tick);
        updatePlayerAnim(dt);
    }
    else
    {
        rebuildGridIfNeeded();
        updatePlacePreview();
        editViewport();
        updatePlayerAnim(dt);
    }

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
    m_playerAnim.setSheet(nullptr);
    m_playerAnim.clearClips();
    m_playerSheets.clear();
    m_playerSheet = SpriteSheet{};
    m_texWhite    = Texture2D{};
    m_texPlatform = Texture2D{};
    m_texCoin     = Texture2D{};
    m_texHillFar  = Texture2D{};
    m_texHillMid  = Texture2D{};
    m_quad        = Mesh{};
    m_boxOutline  = LineMesh{};
    m_gridMinor   = LineMesh{};
    m_gridMajor   = LineMesh{};
    audio().stopAll();
    m_sfxJump.reset();
    m_sfxCoin.reset();
    m_sfxReset.reset();
}
