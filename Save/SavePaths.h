#pragma once

#include "Save/SaveTypes.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Dark::Save
{
    std::filesystem::path savesDirectory();
    // Where saves go for an install at exeDir. <exeDir>/portable.txt opts in to <exeDir>/Saves.
    // An <exeDir>/Saves that already holds saves stays in use so they remain visible. Otherwise
    // profileSaves (%LOCALAPPDATA%/DarkEngine6/Saves), or <exeDir>/Saves when that is empty or not
    // writable. Creates the chosen folder; empty when none is writable.
    std::filesystem::path pickSavesDirectory(const std::filesystem::path& exeDir, const std::filesystem::path& profileSaves);
    // Tests point every save call at a scratch folder so they never touch the player's saves.
    // Empty restores the normal choice.
    void setSavesDirectoryOverride(const std::filesystem::path& dir);
    bool                  validSaveFileName(std::string_view name);
    SaveResult            makeSaveName(SaveKind kind, std::string& outName);

    struct SaveFileInfo
    {
        std::string           name;
        std::filesystem::path path;
        uint64_t              size = 0;
    };

    SaveResult listSaveFiles(std::vector<SaveFileInfo>& out);
    // Files renamed to *.json.corrupt by quarantine. dir overload is for tests.
    SaveResult listCorruptSaveFiles(std::vector<SaveFileInfo>& out);
    SaveResult listCorruptSaveFiles(const std::filesystem::path& dir, std::vector<SaveFileInfo>& out);
    void       trimCorruptSaves(int cap = kMaxCorruptSaves);
    void       trimCorruptSaves(const std::filesystem::path& dir, int cap);
    void       deleteStaleTemps();

} // namespace Dark::Save
