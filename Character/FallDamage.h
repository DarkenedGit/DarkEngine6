#pragma once

#include "Combat/CombatSystem.h"
#include "Combat/DamageEvent.h"
#include "ECS/Entity.h"
#include "ECS/World.h"
#include "Math/Vector3f.h"
#include "Scene/EntityCombat.h"

namespace Dark
{

    // verticalSpeed is metres per second. Negative is downward. Damage starts once the
    // downward speed is past minSpeed. damagePerSpeed of 0 turns the character off. A cap of 0 does not cap.
    inline float fallDamageAmount(float verticalSpeed, float minSpeed, float damagePerSpeed, float cap)
    {
        if (!(damagePerSpeed > 0.0f) || !(minSpeed >= 0.0f))
            return 0.0f;
        if (!(verticalSpeed < 0.0f))
            return 0.0f;
        const float downward = -verticalSpeed;
        if (!(downward > minSpeed))
            return 0.0f;
        float damage = (downward - minSpeed) * damagePerSpeed;
        if (cap > 0.0f && damage > cap)
            damage = cap;
        return damage;
    }

    // Source stays empty so the combat self-hit filter does not drop the landing.
    inline Combat::ResolveResult applyFallDamage(World& world, Combat::CombatSystem& combat, Entity target, float verticalSpeed, const EntityCombat& profile, const Math::Vector3f& at)
    {
        Combat::ResolveResult none{};
        const float           amount = fallDamageAmount(verticalSpeed, profile.fallMinSpeed, profile.fallDamagePerSpeed, profile.fallDamageCap);
        if (!(amount > 0.0f) || !target.valid())
            return none;
        Combat::DamageEvent ev{};
        ev.target   = target;
        ev.type     = Combat::DamageType::Crush;
        ev.amount   = amount;
        ev.hitPoint = at;
        ev.hitDir   = Math::Vector3f{ 0.0f, -1.0f, 0.0f };
        ev.flags    = Combat::DamageFlags::None;
        return combat.resolve(world, ev);
    }

} // namespace Dark
