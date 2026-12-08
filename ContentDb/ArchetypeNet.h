#pragma once

#include "ContentDb/ContentDb.h"
#include "Core/Log.h"
#include "Network/NetTypes.h"

#include <cstdint>
#include <string_view>

namespace Dark
{

    // Maps an archetype onto the legacy prefab and the replication table.
    // A known prefab with index 0 is the legacy SpawnPayload. Replicate adds the table index.
    inline bool archetypeNetRegistration(std::string_view archetypeId, NetPrefab& prefab, uint16_t& archetypeIndex)
    {
        prefab          = NetPrefab::Unknown;
        archetypeIndex  = 0;
        const Archetype* arch = findArchetype(archetypeId);
        if (!arch)
            return false;
        prefab = prefabFromName(arch->netPrefab);
        if (arch->replicate)
            archetypeIndex = replicationIndex(arch->name);
        return prefab != NetPrefab::Unknown || arch->replicate;
    }

    enum class NetSpawnArchetype : uint8_t
    {
        Legacy,   // index 0: the prefab alone names the replica
        Resolved, // the client's table holds a replicated archetype that agrees with the prefab
        Fallback, // the index is unusable here; the known prefab is used instead
        Refused,  // the index is unusable and the prefab is Unknown: nothing to spawn
    };

    struct NetSpawnResolution
    {
        NetSpawnArchetype kind      = NetSpawnArchetype::Legacy;
        const Archetype*  archetype = nullptr; // set only for Resolved
        // The wire prefab when known, else the resolved archetype's net prefab (may stay Unknown).
        NetPrefab         prefab    = NetPrefab::Unknown;
    };

    // `named` is the archetype the client's replication table holds at `index`, or null when the
    // index is out of range or names nothing loaded. The index is unusable when it is out of
    // range, names an archetype that is disabled or not replicated here, or names one whose net
    // prefab is known and differs from a known wire prefab (the tables disagree despite the
    // content hash, e.g. after a hot reload).
    inline NetSpawnResolution classifyNetSpawnArchetype(NetPrefab prefab, uint16_t index, const Archetype* named)
    {
        NetSpawnResolution out;
        out.prefab = prefab;
        if (index == 0)
            return out;
        bool usable = named && named->enabled && named->replicate;
        if (usable)
        {
            const NetPrefab declared = prefabFromName(named->netPrefab);
            usable                   = prefab == NetPrefab::Unknown || declared == NetPrefab::Unknown || declared == prefab;
            if (usable)
            {
                out.kind      = NetSpawnArchetype::Resolved;
                out.archetype = named;
                if (prefab == NetPrefab::Unknown)
                    out.prefab = declared;
                return out;
            }
        }
        out.kind = prefab == NetPrefab::Unknown ? NetSpawnArchetype::Refused : NetSpawnArchetype::Fallback;
        return out;
    }

    // Main thread only (reads the content database). Logs Fallback and Refused.
    inline NetSpawnResolution resolveNetSpawnArchetype(NetPrefab prefab, uint16_t index)
    {
        const std::string*       name  = index != 0 ? replicationName(index) : nullptr;
        const Archetype*         named = name ? findArchetype(*name) : nullptr;
        const NetSpawnResolution out   = classifyNetSpawnArchetype(prefab, index, named);
        if (out.kind == NetSpawnArchetype::Fallback)
            DE_LOG_WARN(LogCategory::Networking, "Net: spawn archetype index {} ({}) is not usable here; using prefab {}", index, name ? std::string_view(*name) : std::string_view("out of range"),
                        static_cast<unsigned>(prefab));
        else if (out.kind == NetSpawnArchetype::Refused)
            DE_LOG_WARN(LogCategory::Networking, "Net: spawn archetype index {} ({}) is not usable here and the prefab is unknown; spawn refused", index,
                        name ? std::string_view(*name) : std::string_view("out of range"));
        return out;
    }

} // namespace Dark
