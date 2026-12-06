#pragma once

#include "ECS/Entity.h"
#include "Network/Replication.h"

#include <cstdint>

namespace Dark
{
    // Parts of an attacker's hit feedback. A prediction plays some of them at once; the host's
    // HitEvent then plays only the rest.
    namespace HitCue
    {
        constexpr uint8_t Impact  = 1 << 0; // impact sound at the hit point
        constexpr uint8_t HitStop = 1 << 1; // attacker hit stop and turn to the target
        constexpr uint8_t Block   = 1 << 2; // target block animation; attacker recoil, shake and flinch
        constexpr uint8_t Wound   = 1 << 3; // pain, grunt, blood burst and decal
        constexpr uint8_t Grunt   = 1 << 4; // takedown grunt
    } // namespace HitCue

    // What a client plays at once for its own attack on a host actor. Damage and death are never
    // predicted, so neither are wounds.
    uint8_t predictedHitCues(NetAttackKind kind);
    // Everything the host's HitEvent calls for; attacker-only cues only when `mine`.
    uint8_t hostHitCues(const NetHitEvent& hit, bool mine);

    enum class HitReconcile : uint8_t
    {
        Unpredicted, // not a numbered request of ours: play everything
        Confirmed,   // the prediction stands: play only what it did not
        Late,        // confirmed after the prediction timed out or was refused: play only what it did not
        Duplicate,   // already reconciled: play nothing
    };

    // Client: tracks this peer's numbered attack requests until the host answers each with a
    // HitEvent or an AttackReject. Request numbers run 1-255 and wrap; 0 means unnumbered.
    class HitPredictor
    {
    public:
        // Unanswered predictions are dropped after this long (several round trips).
        static constexpr float kTimeout = 1.0f;

        uint8_t begin(EntityID target, NetAttackKind kind, uint8_t cues);
        // Records the PlayRuntime hit-stop stamp this prediction set, so a later refusal can tell
        // whether that stop is still the one running.
        void noteHitStop(uint8_t seq, uint32_t stamp);
        // A HitEvent answering `seq` arrived. `cues` receives what the prediction already played.
        HitReconcile confirm(uint8_t seq, uint8_t& cues);
        // The host refused `seq`. False when nothing was pending under it. `age` is seconds since begin().
        // `hitStopStamp`, when not null, receives the stamp from noteHitStop (0 if none).
        bool reject(uint8_t seq, uint8_t& cues, float& age, uint32_t* hitStopStamp = nullptr);
        // Ages predictions; returns how many timed out.
        int  tick(float dt);
        bool pending(uint8_t seq) const { return seq != 0 && m_slots[seq].state == State::Pending; }
        int  pendingCount() const;
        void clear();

    private:
        enum class State : uint8_t
        {
            Free,
            Pending,
            Confirmed,
            Dropped,
        };
        struct Slot
        {
            State         state  = State::Free;
            uint8_t       cues   = 0;
            NetAttackKind kind   = NetAttackKind::None;
            EntityID      target        = 0;
            float         age           = 0.0f;
            uint32_t      hitStopStamp  = 0;
        };

        Slot    m_slots[256]{};
        uint8_t m_last = 0;
    };

} // namespace Dark
