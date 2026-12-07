#pragma once

#include "Core/UUID.h"
#include "ECS/Entity.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace Dark
{
    class World;

    enum class PersistOrigin : uint8_t
    {
        Authored = 0,
        Procedural,
        Spawned
    };

    struct PersistentIdComponent
    {
        static constexpr const char* kTypeName = "PersistentId";

        UUID          id{ 0ull };
        PersistOrigin origin = PersistOrigin::Authored;
        std::string   archetype;
        // The id an older build derived from legacy (ANSI) path text, when it differs from id.
        // Loading a save also matches it, so saves written before keys moved to UTF-8 still apply.
        // Never written; zero when there is none.
        UUID          legacyId{ 0ull };
    };

    UUID makeProceduralId(std::string_view key);

    PersistentIdComponent& stampPersistentId(World& world, Entity e, UUID id, PersistOrigin origin, std::string_view archetype);
    PersistentIdComponent& stampProceduralId(World& world, Entity e, std::string_view key, std::string_view archetype = {});
    PersistentIdComponent& stampAuthoredId(World& world, Entity e, std::string_view scenePath, int index, std::string_view type);
    // The id comes from the UTF-8 path text; legacyId from the ANSI text an older build used, when
    // it exists and differs.
    PersistentIdComponent& stampSceneAuthoredId(World& world, Entity e, const std::filesystem::path& scenePath, int index, std::string_view type);
    // As above with both texts given. legacyScenePath may be empty.
    PersistentIdComponent& stampAuthoredIdTexts(World& world, Entity e, std::string_view scenePath, std::string_view legacyScenePath, int index, std::string_view type);
    PersistentIdComponent& stampSpawned(World& world, Entity e, std::string_view archetype);

    const char* persistOriginName(PersistOrigin origin);
    bool        tryParsePersistOrigin(std::string_view text, PersistOrigin& out);

} // namespace Dark
