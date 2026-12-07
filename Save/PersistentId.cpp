#include "Save/PersistentId.h"

#include "ECS/World.h"
#include "Save/SaveTypes.h"
#include "Core/PathText.h"

#include <format>
#include <string>

namespace Dark
{
    UUID makeProceduralId(std::string_view key)
    {
        uint64_t hash = Save::fnv1a64(key.data(), key.size());
        hash |= (1ull << 63);
        return UUID{ hash };
    }

    PersistentIdComponent& stampPersistentId(World& world, Entity e, UUID id, PersistOrigin origin, std::string_view archetype)
    {
        PersistentIdComponent* existing = world.get<PersistentIdComponent>(e);
        PersistentIdComponent& slot     = existing ? *existing : world.emplace<PersistentIdComponent>(e);
        slot.id                         = id;
        slot.origin                     = origin;
        slot.archetype.assign(archetype.data(), archetype.size());
        slot.legacyId = UUID{ 0ull };
        return slot;
    }

    PersistentIdComponent& stampProceduralId(World& world, Entity e, std::string_view key, std::string_view archetype)
    {
        return stampPersistentId(world, e, makeProceduralId(key), PersistOrigin::Procedural, archetype);
    }

    PersistentIdComponent& stampAuthoredId(World& world, Entity e, std::string_view scenePath, int index, std::string_view type)
    {
        const std::string key = std::format("scene/{}/{}/{}", scenePath, index, type);
        return stampPersistentId(world, e, makeProceduralId(key), PersistOrigin::Authored, type);
    }

    PersistentIdComponent& stampAuthoredIdTexts(World& world, Entity e, std::string_view scenePath, std::string_view legacyScenePath, int index, std::string_view type)
    {
        PersistentIdComponent& slot = stampAuthoredId(world, e, scenePath, index, type);
        if (!legacyScenePath.empty() && legacyScenePath != scenePath)
        {
            const std::string legacyKey = std::format("scene/{}/{}/{}", legacyScenePath, index, type);
            slot.legacyId               = makeProceduralId(legacyKey);
        }
        return slot;
    }

    PersistentIdComponent& stampSceneAuthoredId(World& world, Entity e, const std::filesystem::path& scenePath, int index, std::string_view type)
    {
        return stampAuthoredIdTexts(world, e, pathUtf8(scenePath), pathLegacyText(scenePath), index, type);
    }

    PersistentIdComponent& stampSpawned(World& world, Entity e, std::string_view archetype)
    {
        return stampPersistentId(world, e, UUID{}, PersistOrigin::Spawned, archetype);
    }

    const char* persistOriginName(PersistOrigin origin)
    {
        switch (origin)
        {
        case PersistOrigin::Authored:    return "authored";
        case PersistOrigin::Procedural:  return "procedural";
        case PersistOrigin::Spawned:     return "spawned";
        }
        return "authored";
    }

    bool tryParsePersistOrigin(std::string_view text, PersistOrigin& out)
    {
        if (text == "authored")
        {
            out = PersistOrigin::Authored;
            return true;
        }
        if (text == "procedural")
        {
            out = PersistOrigin::Procedural;
            return true;
        }
        if (text == "spawned")
        {
            out = PersistOrigin::Spawned;
            return true;
        }
        return false;
    }

} // namespace Dark
