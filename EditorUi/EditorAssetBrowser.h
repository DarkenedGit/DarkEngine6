#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Dark
{

    struct AssetBrowserListing
    {
        struct AssetEntry
        {
            bool        folder    = false;
            bool        placeable = false;
            std::string name;
            std::string virt;
        };

        std::filesystem::path   root;
        std::string             relPath;
        char                    filter[64]{};
        std::vector<AssetEntry> entries;
        bool                    listDirty = true;
    };

    struct AssetPlaceRow
    {
        std::string hotkey;
        std::string name;
        std::string label;
        std::string icon;
    };

    void refreshAssetListing(AssetBrowserListing& listing);

    void drawAssetBrowser(AssetBrowserListing& listing, bool* open, bool createOk, const char* modeName, uint64_t folderIconId,
                          uint64_t fileIconId, void (*onPlace)(void* user, const char* archetypeId, const char* modelPath, bool useMouse),
                          void* user, uint64_t (*iconForArchetype)(void* user, const char* archetypeId),
                          void (*collectPlaceable)(void* user, const char* modeName, std::vector<AssetPlaceRow>& out));

    void drawAssetDropTarget(void (*onPlace)(void* user, const char* archetypeId, const char* modelPath, bool useMouse), void* user);

} // namespace Dark
