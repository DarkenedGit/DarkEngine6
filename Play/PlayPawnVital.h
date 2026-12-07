#pragma once

#include "Character/HealthComponent.h"
#include "ECS/World.h"
#include "Play/PlaySession.h"

namespace Dark
{

    // Client: reports the local pawn's hp through onPawnVital. The callback user is the
    // app pointer the shell registered. No-op on the host, or when the hook, world, or
    // pawn health is missing.
    inline void reportLocalPawnVital(const PlayHost& host)
    {
        if (host.simAuthority || !host.onPawnVital || !host.world)
            return;
        const Entity           pawn = host.player;
        const HealthComponent* hc   = pawn.valid() ? host.world->get<HealthComponent>(pawn) : nullptr;
        if (!hc)
            return;
        host.onPawnVital(host.user, pawn, hc->health.hp());
    }

} // namespace Dark
