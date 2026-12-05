#pragma once

#include "Combat/DamageEvent.h"

namespace Dark
{
    class World;
}

namespace Dark::Combat
{

    // Marks an entity whose health and body another peer decides. CombatSystem::resolve never
    // mitigates or applies damage to it: the event goes to `forward` (when set) and the result is
    // filtered and forwarded. A network host puts this on each remote player's pawn and forwards
    // to that player; a client puts it on host-simulated actors.
    struct RemoteAuthorityComponent
    {
        static constexpr const char* kTypeName = "RemoteAuthority";

        using ForwardFn = void (*)(World& world, const DamageEvent& ev, void* user);
        ForwardFn forward = nullptr;
        void*     user    = nullptr;
    };

} // namespace Dark::Combat
