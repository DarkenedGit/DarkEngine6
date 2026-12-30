#include "EditorApp.h"

#include "Core/Log.h"
#include "Core/Paths.h"
#include "Core/PathText.h"
#include "Scene/SceneFile.h"
#include "Ui/Icons.h"

#include <imgui.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

using namespace Dark;

namespace
{
    constexpr const char* kUnsavedTitle = "Unsaved changes";

    uint64_t fnv1a64(const std::string& text)
    {
        uint64_t h = 1469598103934665603ull;
        for (const char c : text)
        {
            h ^= static_cast<uint8_t>(c);
            h *= 1099511628211ull;
        }
        return h;
    }
} // namespace

uint64_t EditorApp::sceneSnapshotHash()
{
    SceneFileData data{};
    buildSceneData(data);
    return fnv1a64(sceneToJsonString(data));
}

void EditorApp::markSceneClean()
{
    m_savedSceneHash       = sceneSnapshotHash();
    m_savedTrailGeneration = m_trailGeneration;
    m_savedTerrainRevision = m_terrainEditRevision;
}

void EditorApp::onDeviceLost(bool deviceRemoved)
{
    const char* why = deviceRemoved ? "device removed" : "present failed";
    if (!sceneDirty())
    {
        DE_LOG_ERROR("Editor: {} — scene was clean, no recovery file", why);
        return;
    }

    std::filesystem::path path;
    if (!m_scenePath.empty())
    {
        // Appended suffix, so this cannot replace the scene the user saved.
        path = m_scenePath;
        path += ".recovery.json";
    }
    else
    {
        const std::filesystem::path root = userDataDirectory();
        if (root.empty())
        {
            DE_LOG_ERROR("Editor: {} — scene is dirty and there is no scene path or user data directory", why);
            return;
        }
        path = root / "Saves" / "unsaved.recovery.json";
    }

    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
    {
        DE_LOG_ERROR("Editor: {} — could not create recovery folder {}", why, pathUtf8(path.parent_path()));
        return;
    }

    SceneFileData data{};
    buildSceneData(data);
    std::string err;
    if (!saveSceneToJson(path, data, &err))
    {
        DE_LOG_ERROR("Editor: {} — recovery save failed — {}", why, err);
        return;
    }
    DE_LOG_ERROR("Editor: {} — recovery written to {}", why, pathUtf8(path));
}

bool EditorApp::sceneDirty()
{
    if (m_playMode)
        return m_dirtyAtPlayStart;
    if (m_trailGeneration != m_savedTrailGeneration || m_terrainEditRevision != m_savedTerrainRevision)
        return true;
    return sceneSnapshotHash() != m_savedSceneHash;
}

void EditorApp::runDiscardAction(DiscardAction action, const std::filesystem::path& loadStart)
{
    switch (action)
    {
    case DiscardAction::NewScene:
        newScene3D();
        break;
    case DiscardAction::LoadScene:
        loadSceneWithDialog(loadStart);
        break;
    case DiscardAction::Quit:
        requestQuit();
        break;
    case DiscardAction::None:
        break;
    }
}

bool EditorApp::requestDiscardGuard(DiscardAction action, const std::filesystem::path& loadStart)
{
    if (m_discardAction != DiscardAction::None)
        return false; // a prompt is already showing; its answer decides
    if (!sceneDirty())
    {
        runDiscardAction(action, loadStart);
        return true;
    }
    m_discardAction     = action;
    m_discardLoadStart  = loadStart;
    m_discardPromptOpen = true;
    return false;
}

bool EditorApp::onWindowCloseRequested(void* user)
{
    EditorApp* self = static_cast<EditorApp*>(user);
    if (!self->m_imgui.isReady())
        return true; // no UI to draw the prompt in: close as before
    // The hook only returns whether WM_CLOSE should proceed. It must not draw ImGui or destroy the window.
    return self->requestDiscardGuard(DiscardAction::Quit);
}

void EditorApp::drawUnsavedChangesPrompt()
{
    if (m_discardAction == DiscardAction::None)
        return;
    // Escape must not cancel on the open frame: handleEditorCommands already saw this press and opened the prompt.
    // Repeat is off so a held Escape cannot cancel after the key-repeat delay.
    const bool openedThisFrame = m_discardPromptOpen;
    if (m_discardPromptOpen)
    {
        ImGui::OpenPopup(kUnsavedTitle);
        m_discardPromptOpen = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kUnsavedTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;

    DiscardAction run = DiscardAction::None;
    bool          cancel = false;

    ImGui::Text("\"%s\" has unsaved changes.", m_sceneName.c_str());
    if (m_playMode)
        ImGui::TextDisabled("Stop Play mode to save.");
    ImGui::Spacing();

    ImGui::BeginDisabled(m_playMode);
    if (ImGui::Button(ICON_FA_FLOPPY_DISK "  Save"))
    {
        const bool saved = m_scenePath.empty() ? saveSceneWithDialog() : saveScene();
        if (saved)
            run = m_discardAction;
        else
            DE_LOG_WARN("Editor: save did not complete; the prompt stays open");
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Discard"))
        run = m_discardAction;
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || (!openedThisFrame && ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        cancel = true;

    if (run != DiscardAction::None || cancel)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();

    if (run != DiscardAction::None || cancel)
    {
        const std::filesystem::path loadStart = m_discardLoadStart;
        m_discardAction = DiscardAction::None;
        m_discardLoadStart.clear();
        runDiscardAction(run, loadStart);
    }
}
