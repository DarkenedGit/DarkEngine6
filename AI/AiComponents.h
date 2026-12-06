#pragma once

#include "AI/Awareness.h"
#include "AI/Brain.h"
#include "ECS/Entity.h"
#include "ECS/Persist.h"
#include "AI/Pathfinder.h"
#include "AI/WolfApproach.h"
#include "Combat/HitPart.h"
#include "Math/Vector3f.h"

#include <memory>
#include <vector>

namespace Dark
{

    // One combat bark. GuardVoice speaks it and clears it. Hits outrank a heard shot.
    enum class GuardBark : uint8_t
    {
        None = 0,
        Shot,
        HitHead,
        HitChest,
        HitArm,
        HitLeg,
        HitWaist,
        HitBody,
    };

    inline bool guardBarkIsHit(GuardBark bark)
    {
        return bark >= GuardBark::HitHead;
    }

    inline GuardBark guardBarkForPart(Combat::HitPart part)
    {
        switch (part)
        {
        case Combat::HitPart::Head:     return GuardBark::HitHead;
        case Combat::HitPart::Chest:    return GuardBark::HitChest;
        case Combat::HitPart::RightArm:
        case Combat::HitPart::LeftArm:  return GuardBark::HitArm;
        case Combat::HitPart::RightLeg:
        case Combat::HitPart::LeftLeg:  return GuardBark::HitLeg;
        case Combat::HitPart::Waist:    return GuardBark::HitWaist;
        case Combat::HitPart::None:     return GuardBark::HitBody;
        }
        return GuardBark::HitBody;
    }

    struct SightComponent
    {
        static constexpr const char* kTypeName = "Sight";
        float                        coneDeg = 70.0f;
        float                        range   = 25.0f;
    };

    struct PathAgentComponent
    {
        static constexpr const char* kTypeName = "PathAgent";
        AI::PathResult               path;
        int                          waypoint = 0;
        // Deadlines in AI clock seconds. They compare against the double clock, so they stay double.
        double                       repathAt = 0.0;
        // A moving goal replans no sooner than this.
        double                       repathMinAt = 0.0;
        float                        radius   = 0.8f;
    };

    struct AiAgentComponent
    {
        static constexpr const char* kTypeName    = "AiAgent";
        static constexpr uint16_t    kSaveVersion = 1;
        static const PersistFns      kPersist;
        Math::Vector3f               forward{ Math::Vect3f::Z_AXIS };
        Math::Vector3f               planarVelocity{};
        Math::Vector3f               lastSeen{};
        Math::Vector3f               wanderDest{};
        Math::Vector3f               helpPos{};
        float                        deadFor     = 0.0f;
        float                        assistLeft  = 0.0f;
        float                        fleeLeft    = 0.0f;
        float                        footstepAcc = 0.0f;
        float                        attackGap   = 0.0f;
        float                        attackPause = 0.0f;
        float                        repositionLeft = 0.0f;
        float                        meleeWindup = 0.0f;
        int                          attackChain = 0;
        int                          lastAttack  = -1;
        int                          meleeAttack = -1;
        bool                         preferOtherAttack = false;
        // One roll per visit to a rush band. Not saved. Close keeps the normal approach.
        bool                         approachClose = false;
        uint32_t                     approachSalt  = 1;
        int                          rushAttack    = -1;
        float                        rushWindup    = 0.0f;
        float                        rushLeft      = 0.0f;
        bool                         givenUp     = false;
        // The player this agent pursues (DE6-112: any player's pawn). Not saved; re-picked each tick.
        EntityID                     targetId    = 0;
        Math::Vector3f               repositionDest{};
        bool                         hasLastSeen = false;
        // Set on a wolf's notice and kept through Memory so a brief lose does not re-roll the side.
        AI::WolfStalk                stalk       = AI::WolfStalk::Inactive;
        AI::WolfApproachSide         stalkSide   = AI::WolfApproachSide::Behind;
        Math::Vector3f               stalkDest{};
        float                        stalkLeft   = 0.0f;
        float                        circleLeft  = 0.0f;
        float                        circleDir   = 1.0f;
        bool                         inDuel      = false;
        float                        guardLeft   = 0.0f;
        float                        hitWindow   = 0.0f;
        int                          hitsTaken   = 0;
        AI::AwarenessState           aware{};
        float                        lookLeft    = 0.0f;
        Math::Vector3f               searchDest{};
        float                        stuckFor    = 0.0f;
        float                        reactLeft   = 0.0f;
        float                        boostLeft   = 0.0f;
        float                        holdYaw     = 0.0f;
        float                        glanceLeft  = 0.0f;
        bool                         reacting    = false;
        bool                         bodyFound   = false;
        bool                         carried     = false;
        bool                         passive     = false;
        float                        lostFor     = 0.0f;
        uint32_t                     squad       = 0; // 0 = no squad. Squad mates share alerts at any distance.
        Math::Vector3f               lastAlivePos{};
        bool                         missingReported = false;
        bool                         reportMissing   = false;
        std::vector<uint64_t>        checkedHides; // Hide spots this search already checked. Not saved.
        // This alert already radioed its first sighting. Cleared when the guard leaves Alert. Not saved.
        bool                         spotCalled  = false;
        // Spoken reaction waiting for GuardVoice. Not saved. A hit replaces a shot. A shot does not replace a hit.
        GuardBark                    pendingBark = GuardBark::None;
        // A new shot stays unarmed so a hit later in the same frame can replace it before it is spoken.
        // GuardVoice arms a shot the first time it sees one. A repeat of the same bark does not clear this. Not saved.
        bool                         barkArmed   = false;
        // Heard Weapon, Impact, or Voice. Not saved. Zeroed on respawn and when the guard returns to Calm.
        float                        soundInvestigateDelay = 0.0f;
        float                        soundCueLoudness      = 0.0f;
        float                        soundCueDistance      = 0.0f;
        // Point-blank sound Alert. Holds while the cue remains, then alertLoseSeconds. Not saved.
        bool                         hearingAlert = false;
        // False until a movement file or the dev-tools speed slider writes walk and run.
        // Tick keeps using PackSettings while this is false.
        bool                         authoredMove = false;
        float                        walkSpeed     = 0.0f;
        float                        runSpeed      = 0.0f;
        float                        acceleration  = 0.0f; // m/s^2 toward walk and run. 0 snaps.
        float                        slideMinWallXZ = 0.5f;
        // Throwable search. Not saved. lurePoint is a copied world position.
        bool                         lureSearch  = false;
        bool                         lureReached = false;
        float                        lureLeft    = 0.0f;
        uint32_t                     lureSalt    = 1;
        Math::Vector3f               lurePoint{};
        Math::Vector3f               lureDest{};
        // Spawn pose. Respawn puts the unit back here. Not required in older saves.
        bool                         hasHome = false;
        Math::Vector3f               home{};
    };

    inline void requestGuardBark(AiAgentComponent& ai, GuardBark bark)
    {
        if (bark == GuardBark::None)
            return;
        if (guardBarkIsHit(ai.pendingBark) && !guardBarkIsHit(bark))
            return;
        if (ai.pendingBark != bark)
            ai.barkArmed = guardBarkIsHit(bark);
        ai.pendingBark = bark;
    }

    inline bool hideSpotChecked(const std::vector<uint64_t>& bits, size_t index)
    {
        const size_t word = index >> 6;
        if (word >= bits.size())
            return false;
        return (bits[word] & (uint64_t{ 1 } << (index & 63u))) != 0;
    }

    inline void markHideSpotChecked(std::vector<uint64_t>& bits, size_t index)
    {
        const size_t word = index >> 6;
        if (bits.size() <= word)
            bits.resize(word + 1, 0);
        bits[word] |= uint64_t{ 1 } << (index & 63u);
    }

    // Nearest unchecked hide within maxDistSq of origin, or -1. Distance is horizontal.
    inline int nearestUncheckedHide(const std::vector<Math::Vector3f>& spots, const std::vector<uint64_t>& checked, const Math::Vector3f& origin, float maxDistSq)
    {
        int   spot  = -1;
        float spotD = maxDistSq;
        for (size_t h = 0; h < spots.size(); ++h)
        {
            if (hideSpotChecked(checked, h))
                continue;
            const float dx = spots[h].x - origin.x;
            const float dz = spots[h].z - origin.z;
            const float d  = dx * dx + dz * dz;
            if (d < spotD)
            {
                spotD = d;
                spot  = static_cast<int>(h);
            }
        }
        return spot;
    }

    struct PatrolComponent
    {
        static constexpr const char* kTypeName = "Patrol";
        std::vector<Math::Vector3f>  points;
        int                          next     = 0;
        float                        waitLeft = 0.0f;
        // Set while the guard waits at a stop beside water and looks down into it.
        Math::Vector3f               peerDir{};
        bool                         peering  = false;
    };

    struct BrainComponent
    {
        static constexpr const char* kTypeName    = "Brain";
        static constexpr uint16_t    kSaveVersion = 1;
        static const PersistFns      kPersist;
        std::unique_ptr<AI::Brain>   brain;
    };

    namespace AI
    {
        struct PackSettings
        {
            float assistAllyRadius = 6.0f;
            float assistSeconds    = 5.0f;
            float fleeSeconds      = 4.0f;
            float alertRange       = 18.0f;
            float sprintSpeed      = 6.8f;
            float walkSpeed        = 3.4f;
            float acceleration     = 0.0f; // m/s^2. 0 snaps. Authored agents use the movement file instead.
        };
    } // namespace AI

} // namespace Dark
