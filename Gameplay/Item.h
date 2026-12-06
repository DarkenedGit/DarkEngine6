#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Dark
{

    enum class ItemType : uint8_t
    {
        Weapon,
        Armor,
        Consumable,
        Key,
        Quest,
        Resource,
        Tool,
    };

    enum class EquipSlot : uint8_t
    {
        None,
        Head,
        Chest,
        Light,
        Arms,
        Legs,
        Count,
    };

    struct ItemDef
    {
        const char* id       = "";
        const char* name     = "";
        ItemType    type     = ItemType::Resource;
        EquipSlot   slot     = EquipSlot::None;
        int         maxStack = 1;
        float       heal     = 0.0f;
        float       armor    = 0.0f;
    };

    const ItemDef* findItemDef(std::string_view id);
    // Same lookup as findItemDef. A miss stays quiet so a HUD probe can call it every frame.
    const ItemDef* tryFindItemDef(std::string_view id);
    const char*    itemTypeName(ItemType type);
    const char*    equipSlotName(EquipSlot slot);
    bool           tryParseItemType(std::string_view text, ItemType& out);
    bool           tryParseEquipSlot(std::string_view text, EquipSlot& out);

    // Replaces the catalog with content/items/*.items.json. No files logs an error and leaves it empty.
    void reloadItemCatalog();
    // Adds or updates items from one *.items.json document; `where` names it in warnings.
    // Out-of-range maxStack, heal or armor keep their defaults. False when it is not an items list.
    bool loadItemCatalogJson(std::string_view text, std::string_view where);

    struct LoadoutGrant
    {
        std::string id;
        int         count = 1;
    };

    // content/player/loadout.json. False leaves `out` empty so the caller can use its built-in list.
    bool loadStartingLoadout(std::vector<LoadoutGrant>& out);
    // Parses one loadout document. A missing count keeps 1. A non-numeric or non-positive count
    // logs a warning and grants 1. A count over 9999 logs a warning and is clamped to 9999.
    // False leaves `out` empty when no grant remains.
    bool parseStartingLoadoutJson(std::string_view text, std::string_view where, std::vector<LoadoutGrant>& out);

} // namespace Dark
