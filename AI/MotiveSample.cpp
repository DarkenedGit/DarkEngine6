#include "AI/MotiveSample.h"

#include "Character/HealthComponent.h"
#include "Combat/HitVolumes.h"
#include "Combat/PoiseComponent.h"
#include "Combat/StatusEffectComponent.h"
#include "ECS/World.h"

namespace Dark::AI
{
    namespace
    {
        float clamp01(float value)
        {
            if (value < 0.0f)
                return 0.0f;
            if (value > 1.0f)
                return 1.0f;
            return value;
        }

        bool partDisabled(const Combat::HitVolumesComponent& volumes, Combat::HitPart part)
        {
            const int index = Combat::hitPartIndex(part);
            return index >= 0 && volumes.disableTimer[index] > 0.0f;
        }
    }

    bool fillMotiveBodySample(const World& world, Entity e, MotiveBodySample& out)
    {
        out = {};
        // World::get is not const. This function only reads.
        World& live = const_cast<World&>(world);

        const HealthComponent* health = live.get<HealthComponent>(e);
        if (!health || !health->health.alive())
            return false;

        out.hpLoss          = clamp01(1.0f - health->health.ratio());
        out.timeSinceDamage = health->health.timeSinceDamage();

        if (const Combat::StatusEffectComponent* status = live.get<Combat::StatusEffectComponent>(e))
        {
            out.bleed       = status->has(Combat::StatusId::Bleed);
            out.poison      = status->has(Combat::StatusId::Poison);
            out.ignite      = status->has(Combat::StatusId::Ignite);
            out.fearCc      = status->has(Combat::StatusId::Fear);
            out.shock       = status->has(Combat::StatusId::Shock);
            out.knockedDown = status->knockedDown();
        }
        if (const Combat::PoiseComponent* poise = live.get<Combat::PoiseComponent>(e))
            out.poiseBroken = poise->maxPoise > 0.0f && poise->poise <= 0.0f;
        if (const HitReactionComponent* hit = live.get<HitReactionComponent>(e))
            out.hitStun = hit->hit.stunned() || hit->hit.knockingBack();
        if (const Combat::HitVolumesComponent* volumes = live.get<Combat::HitVolumesComponent>(e))
        {
            out.disabledLegs  = (partDisabled(*volumes, Combat::HitPart::RightLeg) ? 1 : 0) + (partDisabled(*volumes, Combat::HitPart::LeftLeg) ? 1 : 0);
            out.disabledArms  = (partDisabled(*volumes, Combat::HitPart::RightArm) ? 1 : 0) + (partDisabled(*volumes, Combat::HitPart::LeftArm) ? 1 : 0);
            out.headDisabled  = partDisabled(*volumes, Combat::HitPart::Head);
            out.chestDisabled = partDisabled(*volumes, Combat::HitPart::Chest);
            out.waistDisabled = partDisabled(*volumes, Combat::HitPart::Waist);
        }
        return true;
    }

} // namespace Dark::AI
