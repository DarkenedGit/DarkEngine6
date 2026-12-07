#pragma once

#include "ECS/World.h"
#include "Network/Replication.h"
#include "Play/PlaySession.h"
#include "Weapons/WeaponLoadoutComponent.h"

namespace Dark
{

    // Client: copies the local pawn's weapon slot onto its NetworkedComponent, which PawnState sends.
    // The host checks a melee or ranged request against that report. No-op on the host, or when the
    // pawn has no loadout or no NetworkedComponent.
    inline void publishLocalWeaponSlot(const PlayHost& host)
    {
        if (host.simAuthority || !host.world || !host.player.valid())
            return;
        const WeaponLoadoutComponent* wlc = host.world->get<WeaponLoadoutComponent>(host.player);
        NetworkedComponent*           nc  = host.world->get<NetworkedComponent>(host.player);
        if (!wlc || !wlc->loadout || !nc)
            return;
        const int slot = wlc->loadout->slot();
        nc->weaponSlot = slot >= 0 && slot < static_cast<int>(NetWeaponSlot::Count) ? static_cast<uint8_t>(slot) : NetWeaponSlot::Melee;
    }

} // namespace Dark
