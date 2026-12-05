#pragma once

#include "ECS/World.h"
#include "Save/PersistentId.h"
#include "Save/SaveJson.h"
#include "Save/SavePaths.h"
#include "Save/SaveSystem.h"
#include "Save/SaveTypes.h"

#include "third_party/nlohmann/json.hpp"

#include <filesystem>
#include <string>

// Points saves at an empty scratch folder for one test, then back at the suite's folder.
struct ScratchSavesDir
{
    std::filesystem::path dir;
    std::filesystem::path previous;

    explicit ScratchSavesDir(const char* name)
    {
        std::error_code ec;
        previous = Dark::Save::savesDirectory();
        dir      = std::filesystem::temp_directory_path(ec) / name;
        std::filesystem::remove_all(dir, ec);
        Dark::Save::setSavesDirectoryOverride(dir);
    }
    ~ScratchSavesDir()
    {
        Dark::Save::setSavesDirectoryOverride(previous);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    ScratchSavesDir(const ScratchSavesDir&)            = delete;
    ScratchSavesDir& operator=(const ScratchSavesDir&) = delete;
};

inline void armSave(Dark::Save::SaveSystem& save, const Dark::Save::SaveHost& host)
{
    save.setHost(host);
    save.setWorldIdentity(std::filesystem::path(), "", "unit");
}

inline Dark::Save::SaveHost testHost()
{
    Dark::Save::SaveHost host{};
    host.id = "test";
    return host;
}

inline bool componentJson(nlohmann::ordered_json& root, const char* key, nlohmann::ordered_json*& out)
{
    auto payload = root.find("payload");
    if (payload == root.end() || !payload->is_object())
        return false;
    auto entities = payload->find("entities");
    if (entities == payload->end() || !entities->is_array())
        return false;
    for (auto& row : *entities)
    {
        if (!row.is_object())
            continue;
        auto comps = row.find("components");
        if (comps == row.end() || !comps->is_object())
            continue;
        auto comp = comps->find(key);
        if (comp != comps->end() && comp->is_object())
        {
            out = &(*comp);
            return true;
        }
    }
    return false;
}

inline void rehashPayload(nlohmann::ordered_json& root)
{
    auto payload = root.find("payload");
    if (payload == root.end())
        return;
    const std::string compact = payload->dump();
    auto integrity = root.find("integrity");
    if (integrity == root.end() || !integrity->is_object())
        return;
    (*integrity)["payload"] = Dark::Save::toHex16(Dark::Save::fnv1a64(compact.data(), compact.size()));
    (*integrity)["bytes"]   = compact.size();
}

inline bool parseSave(const std::string& text, nlohmann::ordered_json& root)
{
    Dark::Save::SaveResult error = Dark::Save::SaveResult::Ok;
    return Dark::Save::parseDocument(text, root, error) && error == Dark::Save::SaveResult::Ok;
}
