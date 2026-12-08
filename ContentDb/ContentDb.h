#pragma once

#include "ContentDb/ContentId.h"
#include "ECS/Entity.h"
#include "Weapons/Weapon.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Dark
{

    class World;
    class AssetManager;
    class AssetPinTable;
    class Renderer;
    class AiSystem;
    struct CrowModels;

    namespace Audio
    {
        class AudioSystem;
    }
    namespace Terrain
    {
        class TerrainGround;
        class TerrainGrid;
    }

    // Services a behavior may use. Null services mean that behavior cannot run.
    struct ArchetypeSpawnHost
    {
        World*                        world    = nullptr;
        AssetManager*                 assets   = nullptr;
        AssetPinTable*                pins     = nullptr;
        Renderer*                     renderer = nullptr;
        Audio::AudioSystem*           audio    = nullptr;
        const Terrain::TerrainGround* ground   = nullptr;
        AiSystem*                     ai       = nullptr;
        bool (*ensureMesh)(void* user, Entity entity) = nullptr;
        // primitive is "cube", "sphere", "cross", or "none".
        bool (*ensurePrimitive)(void* user, Entity entity, const char* primitive) = nullptr;
        bool (*ensureMarker)(void* user, Entity entity) = nullptr;
        bool (*bindParticleMaterial)(void* user, Entity entity, bool ribbon) = nullptr;
        WeaponHitFn onWeaponHit = nullptr;
        void*        weaponHitUser = nullptr;
        // Scene models in Sandbox refuse a glTF that has no skeleton.
        bool modelAnimatedOnly = false;
        void* user = nullptr;
        // ai.crow reads these. A null flock means that behavior cannot attach.
        CrowModels*                 crows       = nullptr;
        const Terrain::TerrainGrid* crowTerrain = nullptr;
        bool                        crowHomeSet = false;
        float                       crowHomeX   = 0.0f;
        float                       crowHomeZ   = 0.0f;
        uint32_t                    crowSeed    = 1;
        int                         crowSlot    = 0;
    };

    struct EditorMeta
    {
        std::string              label;
        std::string              category;
        std::string              icon;
        std::string              hotkey;
        std::vector<std::string> modes;
        std::string              matchModel;
        std::string              tooltip;
        bool                     hasDefaultScale = false;
        float                    defaultScale[3]{ 1.0f, 1.0f, 1.0f };
        bool                     hasDefaultColor = false;
        float                    defaultColor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    struct ArchetypeComponent
    {
        std::string name;
        std::string paramsJson;
    };

    struct ArchetypeBehavior
    {
        std::string name;
        std::string paramsJson;
    };

    struct Archetype
    {
        ContentId                         id;
        std::string                       name;
        std::string                       baseName;
        int                               version = 1;
        std::vector<ArchetypeComponent>   components;
        std::vector<ArchetypeBehavior>    behaviors;
        EditorMeta                        editor;
        bool                              replicate = false;
        // cube, sphere, platform, or coin. Empty means this archetype is not a NetPrefab prop.
        std::string                       netPrefab;
        bool                              enabled   = true;
        std::string                       packageId;
    };

    // Empty modes means the archetype is offered in every scene mode.
    inline bool archetypeVisibleInMode(const Archetype& archetype, std::string_view modeName)
    {
        if (!archetype.enabled)
            return false;
        if (archetype.editor.modes.empty())
            return true;
        for (const std::string& mode : archetype.editor.modes)
        {
            if (mode == modeName)
                return true;
        }
        return false;
    }

    struct ContentPackage
    {
        std::string                      id;
        std::string                      version;
        std::string                      engine;
        std::filesystem::path            root;
        std::vector<std::string>         depends;
        std::vector<std::string>         loadAfter;
        bool                             enabled = true;
    };

    struct ContentIssue
    {
        std::string packageId;
        std::string message;
    };

    struct ComponentInfo
    {
        std::string_view name;
        uint16_t         version = 1;
        bool (*read)(World& world, Entity entity, std::string_view jsonText, ContentError& err) = nullptr;
        bool (*has)(const World& world, Entity entity)                                          = nullptr;
    };

    struct BehaviorInfo
    {
        std::string_view name;
        bool (*attach)(const ArchetypeSpawnHost& host, Entity entity, std::string_view paramsJson, ContentError& err) = nullptr;
    };

    bool                registerComponent(const ComponentInfo& info);
    bool                registerBehavior(const BehaviorInfo& info);
    const ComponentInfo* findComponent(std::string_view name);
    const BehaviorInfo* findBehavior(std::string_view name);
    void                registerBuiltinContent();

    // Where extra mods are found. The user folder (%LOCALAPPDATA%/DarkEngine6/mods) and
    // <exe>/mods are always scanned. cwd/mods and the parent-of-exe walks are off unless nearby is set.
    struct ContentModSearch
    {
        bool                               nearby = false;
        std::vector<std::filesystem::path> extraModsDirs;
    };

    void                      setContentModSearch(ContentModSearch search);
    const ContentModSearch&   contentModSearch();

    // Discovers content/ plus the configured mod folders, builds the archetype table, and records
    // overlay roots. core always loads first. Among packages whose depends and loadAfter are
    // already satisfied, the smallest id is next. A later package may override an archetype, but
    // it cannot claim the id "core", and the first package with a given id is the one that is kept.
    bool loadContentDatabase(ContentError* err = nullptr);
    bool reloadContentDatabase(ContentError* err = nullptr);
    // True when a watched file changed and the database was rebuilt.
    bool pollContentChanges();
    // True when a watched file changed since the last load. Does not reload; the change stays
    // pending until pollContentChanges or reloadContentDatabase rebuilds the database.
    bool contentFilesChanged();
    void resetContentDatabase();

    // Test helper. Each directory is one package, already in load order. Later roots override.
    bool loadContentPackagesForTest(const std::vector<std::filesystem::path>& rootsInOrder, ContentError* err);
    // Test helper. Directories are discovery order only; id, core, and load-order rules match
    // loadContentDatabase. The host mods.json enable list is not applied.
    bool loadDiscoveredContentPackagesForTest(const std::vector<std::filesystem::path>& rootsInDiscoveryOrder, ContentError* err);
    // Test helper. Same folder scan as loadContentDatabase under the current ContentModSearch.
    std::vector<ContentPackage> discoverContentPackagesForTest();

    const Archetype*              findArchetype(std::string_view idOrShort);
    const Archetype*              findArchetype(ContentId id);
    const std::vector<Archetype>& archetypes();
    const std::vector<ContentPackage>& contentPackages();
    const std::vector<ContentIssue>& contentIssues();
    // A required catalog that is missing or did not load (items, throwables, the starting loadout).
    // Logged as an error once per message and listed by catalogIssues() for the Editor Content panel,
    // the Editor status bar and Sandbox Dev Tools. A content database reload does not clear these.
    void                             reportCatalogIssue(std::string_view source, std::string_view message);
    const std::vector<ContentIssue>& catalogIssues();
    void                             clearCatalogIssues();

    bool        contentHasArchetype(std::string_view idOrShort);

    // What scene parsing reads from the archetype tables, copied on the main thread. The live tables
    // are main-thread only: a hot reload clears and rebuilds them without a lock, so an IO worker
    // reads this copy instead. Lookups match findArchetype: the canonical id first, then aliases;
    // a disabled archetype does not resolve.
    class ArchetypeSnapshot
    {
    public:
        bool   has(std::string_view idOrShort) const;
        bool   hasComponent(std::string_view idOrShort, std::string_view component) const;
        size_t size() const { return m_entries.size(); }

    private:
        friend ArchetypeSnapshot snapshotArchetypes();
        struct Entry
        {
            bool                     enabled = true;
            std::vector<std::string> components;
        };
        const Entry* find(std::string_view idOrShort) const;

        std::vector<Entry>                        m_entries;
        std::unordered_map<std::string, uint32_t> m_byName;  // canonical name -> entry
        std::unordered_map<std::string, uint32_t> m_aliases; // alias key as written -> entry
    };

    // Main thread only. Empty (nothing resolves) until the database is loaded.
    ArchetypeSnapshot snapshotArchetypes();
    // False until loadContentDatabase succeeds. Distinct from a missing id.
    bool        contentDatabaseLoaded();
    const Archetype* archetypeMatchingModelStem(std::string_view stem);

    uint64_t           contentSetHash();
    uint16_t           replicationIndex(std::string_view archetypeName);
    const std::string* replicationName(uint16_t index);

    // Highest priority first. Empty until the database has been loaded.
    std::vector<std::filesystem::path> contentOverlayRoots();

} // namespace Dark
