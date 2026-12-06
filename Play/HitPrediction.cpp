#include "Play/HitPrediction.h"

namespace Dark
{
    uint8_t predictedHitCues(NetAttackKind kind)
    {
        // Ranged hits already spawn their spark locally and have no attacker-side hit stop.
        return kind == NetAttackKind::Melee ? static_cast<uint8_t>(HitCue::Impact | HitCue::HitStop) : 0;
    }

    uint8_t hostHitCues(const NetHitEvent& hit, bool mine)
    {
        if (hit.result & NetHitResult::Blocked)
            return static_cast<uint8_t>(HitCue::Impact | HitCue::Block | (mine ? HitCue::HitStop : 0));
        if (hit.kind == NetAttackKind::Takedown)
            return HitCue::Grunt;
        if (!(hit.result & (NetHitResult::Damaged | NetHitResult::Killed)))
            return 0;
        uint8_t cues = HitCue::Wound;
        if (hit.kind == NetAttackKind::Melee)
            cues |= static_cast<uint8_t>(HitCue::Impact | (mine ? HitCue::HitStop : 0));
        return cues;
    }

    uint8_t HitPredictor::begin(EntityID target, NetAttackKind kind, uint8_t cues)
    {
        m_last     = static_cast<uint8_t>(m_last == 255 ? 1 : m_last + 1);
        Slot& slot = m_slots[m_last];
        slot.state  = State::Pending;
        slot.cues   = cues;
        slot.kind   = kind;
        slot.target       = target;
        slot.age          = 0.0f;
        slot.hitStopStamp = 0;
        return m_last;
    }

    void HitPredictor::noteHitStop(uint8_t seq, uint32_t stamp)
    {
        if (seq != 0 && m_slots[seq].state == State::Pending)
            m_slots[seq].hitStopStamp = stamp;
    }

    HitReconcile HitPredictor::confirm(uint8_t seq, uint8_t& cues)
    {
        cues = 0;
        if (seq == 0)
            return HitReconcile::Unpredicted;
        Slot& slot = m_slots[seq];
        switch (slot.state)
        {
        case State::Pending:
            slot.state = State::Confirmed;
            cues       = slot.cues;
            return HitReconcile::Confirmed;
        case State::Dropped:
            slot.state = State::Confirmed;
            cues       = slot.cues;
            return HitReconcile::Late;
        case State::Confirmed:
            cues = slot.cues;
            return HitReconcile::Duplicate;
        case State::Free:
            break;
        }
        return HitReconcile::Unpredicted;
    }

    bool HitPredictor::reject(uint8_t seq, uint8_t& cues, float& age, uint32_t* hitStopStamp)
    {
        cues = 0;
        age  = 0.0f;
        if (hitStopStamp)
            *hitStopStamp = 0;
        if (seq == 0 || m_slots[seq].state != State::Pending)
            return false;
        Slot& slot = m_slots[seq];
        slot.state = State::Dropped;
        cues       = slot.cues;
        age        = slot.age;
        if (hitStopStamp)
            *hitStopStamp = slot.hitStopStamp;
        return true;
    }

    int HitPredictor::tick(float dt)
    {
        if (!(dt > 0.0f))
            return 0;
        int expired = 0;
        for (Slot& slot : m_slots)
        {
            if (slot.state != State::Pending)
                continue;
            slot.age += dt;
            if (slot.age > kTimeout)
            {
                slot.state = State::Dropped;
                ++expired;
            }
        }
        return expired;
    }

    int HitPredictor::pendingCount() const
    {
        int n = 0;
        for (const Slot& slot : m_slots)
            n += slot.state == State::Pending ? 1 : 0;
        return n;
    }

    void HitPredictor::clear()
    {
        for (Slot& slot : m_slots)
            slot = Slot{};
        m_last = 0;
    }

} // namespace Dark
