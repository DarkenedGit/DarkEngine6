#include "EditorUi/EditorAssetBrowser.h"

#include "Core/ContentRoots.h"
#include "Editor/EditorTypeIcon.h"
#include "Ui/Icons.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace
{
constexpr const char* kAssetDragType = "DE_ASSET";

struct AssetDragPayload
{
    char archetype[96]{};
    char path[192]{};
};

bool containsInsensitive(std::string_view hay, std::string_view needle)
{
    if (needle.empty())
        return true;
    if (needle.size() > hay.size())
        return false;
    auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i)
    {
        bool ok = true;
        for (size_t j = 0; j < needle.size(); ++j)
        {
            if (lower(static_cast<unsigned char>(hay[i + j])) != lower(static_cast<unsigned char>(needle[j])))
            {
                ok = false;
                break;
            }
        }
        if (ok)
            return true;
    }
    return false;
}

void beginAssetDrag(std::string_view archetypeId, const char* path, const char* preview, uint64_t iconId)
{
    if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
        return;
    AssetDragPayload payload{};
    if (!archetypeId.empty())
    {
        const size_t n = archetypeId.size() < sizeof(payload.archetype) - 1 ? archetypeId.size() : sizeof(payload.archetype) - 1;
        std::memcpy(payload.archetype, archetypeId.data(), n);
        payload.archetype[n] = '\0';
    }
    if (path && path[0])
        strncpy_s(payload.path, path, _TRUNCATE);
    ImGui::SetDragDropPayload(kAssetDragType, &payload, sizeof(payload));

    if (iconId != 0)
    {
        ImGui::Image(static_cast<ImTextureID>(iconId), ImVec2(48.0f, 48.0f));
        ImGui::SameLine();
    }

    ImGui::TextUnformatted(preview && preview[0] ? preview : payload.archetype);
    ImGui::EndDragDropSource();
}
} // namespace

namespace Dark
{

    void refreshAssetListing(AssetBrowserListing& listing)
    {
        listing.entries.clear();
        listing.listDirty = false;

        if (listing.root.empty())
        {
            for (const auto& candidate : contentRootCandidates())
            {
                std::error_code ec;
                if (std::filesystem::is_directory(candidate, ec) && !ec)
                {
                    listing.root = candidate;
                    break;
                }
            }
        }
        if (listing.root.empty())
            return;

        std::filesystem::path dir = listing.root;
        if (!listing.relPath.empty())
            dir /= listing.relPath;

        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec) || ec)
            return;

        for (const auto& it : std::filesystem::directory_iterator(dir, ec))
        {
            if (ec)
                break;
            const std::string name = it.path().filename().string();
            if (name.empty() || name[0] == '.')
                continue;
            std::error_code typeEc;
            AssetBrowserListing::AssetEntry entry{};
            entry.name = name;
            if (it.is_directory(typeEc) && !typeEc)
            {
                entry.folder = true;
                listing.entries.push_back(std::move(entry));
                continue;
            }
            std::string ext = it.path().extension().string();
            for (char& c : ext)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext != ".gltf" && ext != ".glb")
                continue;
            entry.placeable = true;
            if (listing.relPath.empty())
                entry.virt = name;
            else
            {
                entry.virt = listing.relPath;
                entry.virt.push_back('/');
                entry.virt += name;
            }
            listing.entries.push_back(std::move(entry));
        }

        std::sort(listing.entries.begin(), listing.entries.end(),
                  [](const AssetBrowserListing::AssetEntry& a, const AssetBrowserListing::AssetEntry& b) {
                      if (a.folder != b.folder)
                          return a.folder && !b.folder;
                      return a.name < b.name;
                  });
    }

    void drawAssetDropTarget(void (*onPlace)(void* user, const char* archetypeId, const char* modelPath, bool useMouse), void* user)
    {
        const ImGuiPayload* payload = ImGui::GetDragDropPayload();
        if (!payload || !payload->IsDataType(kAssetDragType) || payload->DataSize != sizeof(AssetDragPayload))
            return;
        if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left))
            return;

        // A fullscreen overlay becomes a black OS viewport (ViewportsEnable). Accept the drop
        // when the cursor is over the passthrough 3D view, not an editor panel.
        const ImGuiWindow* hovered = ImGui::GetCurrentContext() ? ImGui::GetCurrentContext()->HoveredWindow : nullptr;
        if (hovered)
        {
            const ImGuiWindowFlags skip = ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground;
            if ((hovered->Flags & skip) == 0)
                return;
        }

        const auto* drag = static_cast<const AssetDragPayload*>(payload->Data);
        onPlace(user, drag->archetype, drag->path[0] ? drag->path : nullptr, true);
    }

    void drawAssetBrowser(AssetBrowserListing& listing, bool* open, bool createOk, const char* modeName, uint64_t folderIconId,
                          uint64_t fileIconId, void (*onPlace)(void* user, const char* archetypeId, const char* modelPath, bool useMouse),
                          void* user, uint64_t (*iconForArchetype)(void* user, const char* archetypeId),
                          void (*collectPlaceable)(void* user, const char* modeName, std::vector<AssetPlaceRow>& out))
    {
        if (!open || !*open)
            return;
        if (listing.listDirty)
            refreshAssetListing(listing);

        if (!ImGui::Begin("Assets", open))
        {
            ImGui::End();
            return;
        }

        ImGui::TextDisabled("Drag onto the viewport to place. Double-click places at the camera look.");
        if (ImGui::Button(ICON_FA_ROTATE_RIGHT "  Refresh"))
        {
            listing.root.clear();
            listing.listDirty = true;
            refreshAssetListing(listing);
        }
        ImGui::SameLine();
        if (ImGui::Button("..") && !listing.relPath.empty())
        {
            const size_t slash = listing.relPath.find_last_of('/');
            listing.relPath    = (slash == std::string::npos) ? std::string() : listing.relPath.substr(0, slash);
            listing.listDirty  = true;
            refreshAssetListing(listing);
        }
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##asset_filter", "Filter", listing.filter, sizeof(listing.filter));
        ImGui::Text("content/%s", listing.relPath.empty() ? "" : listing.relPath.c_str());
        ImGui::Separator();

        const std::string_view filter = listing.filter;

        if (ImGui::CollapsingHeader("Place", ImGuiTreeNodeFlags_DefaultOpen))
        {
            std::vector<AssetPlaceRow> placeable;
            if (collectPlaceable)
                collectPlaceable(user, modeName, placeable);
            std::sort(placeable.begin(), placeable.end(), [](const AssetPlaceRow& a, const AssetPlaceRow& b) {
                if (a.hotkey != b.hotkey)
                    return a.hotkey < b.hotkey;
                return a.name < b.name;
            });
            for (const AssetPlaceRow& archetype : placeable)
            {
                const uint64_t icon = iconForArchetype(user, archetype.name.c_str());
                char row[192];
                ImGui::BeginDisabled(!createOk);
                ImGui::PushID(archetype.name.c_str());
                if (drawTypeIconImage(icon))
                    std::snprintf(row, sizeof(row), "%s", archetype.label.c_str());
                else
                    std::snprintf(row, sizeof(row), "%s  %s", iconForContentName(archetype.icon), archetype.label.c_str());
                ImGui::Selectable(row);
                if (createOk)
                    beginAssetDrag(archetype.name, nullptr, archetype.label.c_str(), icon);
                if (createOk && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    onPlace(user, archetype.name.c_str(), nullptr, false);
                ImGui::PopID();
                ImGui::EndDisabled();
            }
        }

        ImGui::Separator();
        if (listing.root.empty())
            ImGui::TextWrapped("No content/ folder found.");
        else
        {
            for (const AssetBrowserListing::AssetEntry& entry : listing.entries)
            {
                if (!containsInsensitive(entry.name, filter))
                    continue;
                ImGui::PushID(entry.name.c_str());
                if (entry.folder)
                {
                    char row[160];
                    if (drawTypeIconImage(folderIconId))
                        std::snprintf(row, sizeof(row), "%s", entry.name.c_str());
                    else
                        std::snprintf(row, sizeof(row), "%s  %s", ICON_FA_FOLDER, entry.name.c_str());
                    if (ImGui::Selectable(row))
                    {
                        if (!listing.relPath.empty())
                            listing.relPath.push_back('/');
                        listing.relPath += entry.name;
                        listing.listDirty = true;
                        refreshAssetListing(listing);
                        ImGui::PopID();
                        break;
                    }
                }
                else
                {
                    char row[160];
                    const uint64_t modelIcon = iconForArchetype(user, "core:model");
                    const uint64_t shown = modelIcon != 0 ? modelIcon : fileIconId;
                    if (drawTypeIconImage(shown))
                        std::snprintf(row, sizeof(row), "%s", entry.name.c_str());
                    else
                        std::snprintf(row, sizeof(row), "%s  %s", ICON_FA_CUBE, entry.name.c_str());
                    ImGui::BeginDisabled(!createOk);
                    ImGui::Selectable(row);
                    if (createOk)
                        beginAssetDrag("core:model", entry.virt.c_str(), entry.name.c_str(), modelIcon);
                    if (createOk && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        onPlace(user, "core:model", entry.virt.c_str(), false);
                    ImGui::EndDisabled();
                }
                ImGui::PopID();
            }
        }

        ImGui::End();
    }

} // namespace Dark
