#include "Gameplay/Item.h"

#include "ContentDb/ContentDb.h"
#include "Core/ContentRoots.h"
#include "Core/Json.h"
#include "Core/Log.h"
#include "Scene/EntityMaster.h"

#include "third_party/nlohmann/json.hpp"

#include <unordered_set>
#include <memory>

namespace Dark
{

    namespace
    {
        using json = nlohmann::json;

        struct OwnedItem
        {
            std::string id;
            std::string name;
            ItemDef     def{};
        };

        std::vector<std::unique_ptr<OwnedItem>>& catalog()
        {
            static std::vector<std::unique_ptr<OwnedItem>> items;
            return items;
        }

        std::vector<std::unique_ptr<OwnedItem>>& retiredItems()
        {
            static std::vector<std::unique_ptr<OwnedItem>> items;
            return items;
        }

        bool& catalogLoaded()
        {
            static bool loaded = false;
            return loaded;
        }

        bool parseItemType(std::string_view text, ItemType& out)
        {
            if (text == "weapon" || text == "Weapon") { out = ItemType::Weapon; return true; }
            if (text == "armor" || text == "Armor") { out = ItemType::Armor; return true; }
            if (text == "consumable" || text == "Consumable") { out = ItemType::Consumable; return true; }
            if (text == "key" || text == "Key") { out = ItemType::Key; return true; }
            if (text == "quest" || text == "Quest") { out = ItemType::Quest; return true; }
            if (text == "resource" || text == "Resource") { out = ItemType::Resource; return true; }
            if (text == "tool" || text == "Tool") { out = ItemType::Tool; return true; }
            return false;
        }

        bool parseEquipSlot(std::string_view text, EquipSlot& out)
        {
            if (text.empty() || text == "none" || text == "None") { out = EquipSlot::None; return true; }
            if (text == "head" || text == "Head") { out = EquipSlot::Head; return true; }
            if (text == "chest" || text == "Chest") { out = EquipSlot::Chest; return true; }
            if (text == "light" || text == "Light") { out = EquipSlot::Light; return true; }
            if (text == "arms" || text == "Arms") { out = EquipSlot::Arms; return true; }
            if (text == "legs" || text == "Legs") { out = EquipSlot::Legs; return true; }
            return false;
        }

        void addOwned(std::string id, std::string name, ItemType type, EquipSlot slot, int maxStack, float heal, float armor)
        {
            for (const std::unique_ptr<OwnedItem>& existing : catalog())
            {
                if (existing && existing->id == id)
                {
                    existing->name = std::move(name);
                    existing->def.name = existing->name.c_str();
                    existing->def.type = type;
                    existing->def.slot = slot;
                    existing->def.maxStack = maxStack;
                    existing->def.heal = heal;
                    existing->def.armor = armor;
                    return;
                }
            }
            std::unique_ptr<OwnedItem> owned = std::make_unique<OwnedItem>();
            owned->id = std::move(id);
            owned->name = std::move(name);
            owned->def.id = owned->id.c_str();
            owned->def.name = owned->name.c_str();
            owned->def.type = type;
            owned->def.slot = slot;
            owned->def.maxStack = maxStack;
            owned->def.heal = heal;
            owned->def.armor = armor;
            catalog().push_back(std::move(owned));
        }

        constexpr uint64_t kMaxItemsJsonBytes = 256u * 1024u;
        constexpr int      kMaxItemStack      = 9999;
        constexpr float    kMaxItemStat       = 1.0e6f;

        // path::string() throws on MSVC when a component is not representable in the active code page.
        std::string pathUtf8(const std::filesystem::path& path)
        {
            const std::u8string u8 = path.generic_u8string();
            return std::string(u8.begin(), u8.end());
        }

        bool loadItemsFile(const std::filesystem::path& path)
        {
            std::string text;
            const TextFileStatus status = readTextFileCapped(path, kMaxItemsJsonBytes, text);
            if (status == TextFileStatus::TooLarge)
                DE_LOG_WARN(LogCategory::Core, "Items: '{}' is over {} bytes", pathUtf8(path), kMaxItemsJsonBytes);
            if (status != TextFileStatus::Ok)
                return false;
            return loadItemCatalogJson(text, pathUtf8(path));
        }

        // Reads key when it is a finite number in [0, kMaxItemStat]; otherwise out stays 0.
        float itemStat(const json& item, const char* key, const std::string& where, const std::string& id)
        {
            float v = 0.0f;
            if (!jsonFloatOr(item, key, v, 0.0f, where.c_str()))
                return 0.0f;
            if (v < 0.0f || v > kMaxItemStat)
            {
                DE_LOG_WARN(LogCategory::Core, "Items: '{}' {} {} is outside [0, {}]", id, key, v, kMaxItemStat);
                return 0.0f;
            }
            return v;
        }
    }

    bool loadItemCatalogJson(std::string_view text, std::string_view whereView)
    {
        const std::string where(whereView);
        const json root = json::parse(text.begin(), text.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object() || !root.contains("items") || !root["items"].is_array())
        {
            DE_LOG_WARN(LogCategory::Core, "Items: '{}' is not an items list", where);
            return false;
        }
        for (const json& item : root["items"])
        {
            if (!item.is_object() || !item.contains("id") || !item["id"].is_string())
                continue;
            const std::string id = item["id"].get<std::string>();
            const std::string name = item.contains("name") && item["name"].is_string() ? item["name"].get<std::string>() : id;
            ItemType type = ItemType::Resource;
            EquipSlot slot = EquipSlot::None;
            if (item.contains("type") && item["type"].is_string())
                parseItemType(item["type"].get<std::string>(), type);
            if (item.contains("slot") && item["slot"].is_string())
                parseEquipSlot(item["slot"].get<std::string>(), slot);
            int maxStack = 1;
            if (jsonIntOr(item, "maxStack", maxStack, 1, where.c_str()) && (maxStack < 1 || maxStack > kMaxItemStack))
            {
                DE_LOG_WARN(LogCategory::Core, "Items: '{}' maxStack {} is outside [1, {}]", id, maxStack, kMaxItemStack);
                maxStack = 1;
            }
            const float heal  = itemStat(item, "heal", where, id);
            const float armor = itemStat(item, "armor", where, id);
            if (!id.empty())
                addOwned(id, name, type, slot, maxStack, heal, armor);
        }
        return true;
    }

    bool tryParseItemType(std::string_view text, ItemType& out)
    {
        if (text == "weapon" || text == "Weapon") { out = ItemType::Weapon; return true; }
        if (text == "armor" || text == "Armor") { out = ItemType::Armor; return true; }
        if (text == "consumable" || text == "Consumable") { out = ItemType::Consumable; return true; }
        if (text == "key" || text == "Key") { out = ItemType::Key; return true; }
        if (text == "quest" || text == "Quest") { out = ItemType::Quest; return true; }
        if (text == "resource" || text == "Resource") { out = ItemType::Resource; return true; }
        if (text == "tool" || text == "Tool") { out = ItemType::Tool; return true; }
        return false;
    }

    bool tryParseEquipSlot(std::string_view text, EquipSlot& out)
    {
        if (text.empty() || text == "none" || text == "None") { out = EquipSlot::None; return true; }
        if (text == "head" || text == "Head") { out = EquipSlot::Head; return true; }
        if (text == "chest" || text == "Chest") { out = EquipSlot::Chest; return true; }
        if (text == "light" || text == "Light") { out = EquipSlot::Light; return true; }
        if (text == "arms" || text == "Arms") { out = EquipSlot::Arms; return true; }
        if (text == "legs" || text == "Legs") { out = EquipSlot::Legs; return true; }
        return false;
    }

    void reloadItemCatalog()
    {
        for (std::unique_ptr<OwnedItem>& row : catalog())
            retiredItems().push_back(std::move(row));
        catalog().clear();
        int files = 0;
        auto scan = [&](const std::filesystem::path& root) {
            const std::filesystem::path dir = root / "items";
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec) || ec)
                return;
            for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir, ec))
            {
                if (ec || !entry.is_regular_file())
                    continue;
                if (!pathUtf8(entry.path().filename()).ends_with(".items.json"))
                    continue;
                if (loadItemsFile(entry.path()))
                    ++files;
            }
        };
        for (const std::filesystem::path& root : contentRootCandidates())
            scan(root);
        const std::vector<std::filesystem::path> overlays = contentOverlayRoots();
        for (auto it = overlays.rbegin(); it != overlays.rend(); ++it)
            scan(*it);
        catalogLoaded() = true;
        if (files == 0)
            reportCatalogIssue("Items", "no *.items.json found; every item lookup will miss");
    }

    bool parseStartingLoadoutJson(std::string_view text, std::string_view where, std::vector<LoadoutGrant>& out)
    {
        out.clear();
        const json root = json::parse(text.begin(), text.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object() || !root.contains("items") || !root["items"].is_array())
            return false;
        const std::string whereText(where);
        for (const json& item : root["items"])
        {
            if (!item.is_object() || !item.contains("id") || !item["id"].is_string())
                continue;
            LoadoutGrant grant;
            grant.id = item["id"].get<std::string>();
            if (grant.id.empty())
                continue;
            if (!jsonIntOr(item, "count", grant.count, 1, whereText.c_str()) || grant.count < 1)
            {
                DE_LOG_WARN(LogCategory::Core, "Items: '{}' loadout count for '{}' is not an integer in [1, {}]; granting 1", whereText, grant.id, kMaxItemStack);
                grant.count = 1;
            }
            else if (grant.count > kMaxItemStack)
            {
                DE_LOG_WARN(LogCategory::Core, "Items: '{}' loadout count for '{}' is over {}; granting {}", whereText, grant.id, kMaxItemStack, kMaxItemStack);
                grant.count = kMaxItemStack;
            }
            out.push_back(std::move(grant));
        }
        return !out.empty();
    }

    bool loadStartingLoadout(std::vector<LoadoutGrant>& out)
    {
        out.clear();
        const std::filesystem::path path = resolveContentFile("player/loadout.json");
        if (path.empty())
            return false;
        std::string text;
        if (readTextFileCapped(path, kMaxItemsJsonBytes, text) != TextFileStatus::Ok)
        {
            DE_LOG_WARN(LogCategory::Core, "Items: '{}' is missing, unreadable or over {} bytes", pathUtf8(path), kMaxItemsJsonBytes);
            return false;
        }
        return parseStartingLoadoutJson(text, pathUtf8(path), out);
    }

    const ItemDef* tryFindItemDef(std::string_view id)
    {
        if (id.empty())
            return nullptr;
        if (!catalogLoaded())
            reloadItemCatalog();
        for (const std::unique_ptr<OwnedItem>& row : catalog())
        {
            if (row && row->id == id)
                return &row->def;
        }
        return nullptr;
    }

    const ItemDef* findItemDef(std::string_view id)
    {
        const ItemDef* def = tryFindItemDef(id);
        if (!def && !id.empty())
        {
            // Once per id. A per-frame lookup of a missing item would otherwise flood the log.
            static std::unordered_set<std::string> warned;
            if (warned.insert(std::string(id)).second)
                DE_LOG_WARN(LogCategory::Core, "Items: '{}' is not in the catalog (warns once)", std::string(id));
        }
        return def;
    }

    const char* itemTypeName(ItemType type)
    {
        switch (type)
        {
        case ItemType::Weapon:     return "Weapon";
        case ItemType::Armor:      return "Armor";
        case ItemType::Consumable: return "Consumable";
        case ItemType::Key:        return "Key";
        case ItemType::Quest:      return "Quest";
        case ItemType::Resource:   return "Resource";
        case ItemType::Tool:       return "Tool";
        }
        return "";
    }

    const char* equipSlotName(EquipSlot slot)
    {
        switch (slot)
        {
        case EquipSlot::Head:  return "Head";
        case EquipSlot::Chest: return "Chest";
        case EquipSlot::Light: return "Light";
        case EquipSlot::Arms:  return "Arms";
        case EquipSlot::Legs:  return "Legs";
        default:               return "";
        }
    }

} // namespace Dark
