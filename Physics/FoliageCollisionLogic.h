#pragma once

// Header-only key, select, diff, and add-budget helpers for foliage collision.
// Included from FoliageCollision.h so Linux tests can use them without linking
// FoliageCollision.cpp (that TU pulls TerrainGrid / d3d12).

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <unordered_set>
#include <vector>

namespace Dark::Physics
{
    inline uint64_t foliageRecordKey(const Terrain::FoliageRecord& rec)
    {
        uint64_t hash = 14695981039346656037ull;
        auto mixBits = [&](uint64_t value) {
            hash ^= value;
            hash *= 1099511628211ull;
        };
        auto mixFloat = [&](float v) {
            uint32_t bits = 0;
            static_assert(sizeof(bits) == sizeof(v), "float is 32 bits");
            std::memcpy(&bits, &v, sizeof(bits));
            mixBits(bits);
        };
        mixFloat(rec.x);
        mixFloat(rec.y);
        mixFloat(rec.z);
        mixFloat(rec.yaw);
        mixFloat(rec.scale);
        mixFloat(rec.pitch);
        mixFloat(rec.tiltYaw);
        mixBits(rec.kind);
        return hash;
    }

    inline void diffFoliageBodyKeys(
        const uint64_t* liveKeys,
        uint32_t liveCount,
        const uint64_t* desiredKeys,
        uint32_t desiredCount,
        std::vector<uint64_t>& outRemove,
        std::vector<uint64_t>& outAdd)
    {
        outRemove.clear();
        outAdd.clear();
        std::unordered_set<uint64_t> desired;
        desired.reserve(desiredCount);
        for (uint32_t i = 0; i < desiredCount; ++i)
        {
            if (desiredKeys)
                desired.insert(desiredKeys[i]);
        }
        std::unordered_set<uint64_t> live;
        live.reserve(liveCount);
        for (uint32_t i = 0; i < liveCount; ++i)
        {
            const uint64_t key = liveKeys ? liveKeys[i] : 0;
            live.insert(key);
            if (desired.find(key) == desired.end())
                outRemove.push_back(key);
        }
        std::unordered_set<uint64_t> added;
        added.reserve(desiredCount);
        for (uint32_t i = 0; i < desiredCount; ++i)
        {
            const uint64_t key = desiredKeys ? desiredKeys[i] : 0;
            if (live.find(key) != live.end())
                continue;
            if (added.insert(key).second)
                outAdd.push_back(key);
        }
    }

    inline uint32_t selectFoliageBodies(
        const Terrain::FoliageRecord* records,
        uint32_t count,
        float playerX,
        float playerZ,
        uint32_t* outIndices,
        uint32_t outCapacity,
        uint32_t* qualified)
    {
        if (qualified)
            *qualified = 0;
        if (!records || count == 0)
            return 0;

        const float radiusSq = kFoliageBodyRadiusM * kFoliageBodyRadiusM;
        struct Cand
        {
            float    distSq = 0.0f;
            uint32_t index  = 0;
        };
        auto nearer = [](const Cand& a, const Cand& b) {
            if (a.distSq < b.distSq)
                return true;
            if (b.distSq < a.distSq)
                return false;
            return a.index < b.index;
        };

        std::vector<Cand> cands;
        cands.reserve(static_cast<size_t>(count) < 4096u ? count : 4096u);
        for (uint32_t i = 0; i < count; ++i)
        {
            const Terrain::FoliageRecord& rec = records[i];
            const uint8_t kind                = rec.kind;
            if (kind != static_cast<uint8_t>(Terrain::FoliageKind::Tree) && kind != static_cast<uint8_t>(Terrain::FoliageKind::Rock))
                continue;
            const float dx = rec.x - playerX;
            const float dz = rec.z - playerZ;
            const float distSq = dx * dx + dz * dz;
            if (!(distSq <= radiusSq))
                continue;
            Cand cand;
            cand.distSq = distSq;
            cand.index  = i;
            cands.push_back(cand);
        }

        if (qualified)
            *qualified = static_cast<uint32_t>(cands.size());

        const uint32_t limit = outCapacity < kMaxLiveFoliageBodies ? outCapacity : kMaxLiveFoliageBodies;
        uint32_t kept        = static_cast<uint32_t>(cands.size());
        if (kept > limit)
        {
            std::nth_element(cands.begin(), cands.begin() + static_cast<std::ptrdiff_t>(limit), cands.end(), nearer);
            kept = limit;
        }
        if (kept > 1)
            std::sort(cands.begin(), cands.begin() + static_cast<std::ptrdiff_t>(kept), nearer);

        if (outIndices)
        {
            for (uint32_t i = 0; i < kept; ++i)
                outIndices[i] = cands[static_cast<size_t>(i)].index;
        }
        return kept;
    }

    // Outcome of one toAdd key that was reached before the per-frame op budget.
    // FillFailed cannot succeed later and does not consume an op. CreateFailed and
    // Duplicate count against the budget. None of these leave the key outstanding.
    enum class FoliageAddDecision : uint8_t
    {
        FillFailed,
        CreateFailed,
        Stored,
        Duplicate
    };

    inline FoliageAddDecision foliageAddDecision(bool fillOk, bool createdOk, bool emplaced)
    {
        if (!fillOk)
            return FoliageAddDecision::FillFailed;
        if (!createdOk)
            return FoliageAddDecision::CreateFailed;
        if (!emplaced)
            return FoliageAddDecision::Duplicate;
        return FoliageAddDecision::Stored;
    }

    inline bool foliageAddConsumesOp(FoliageAddDecision decision)
    {
        return decision != FoliageAddDecision::FillFailed;
    }

    // rebuildPending is only for work not yet attempted because the op budget ran out.
    inline bool foliageBudgetPending(bool removeBudgetHit, bool addBudgetHit)
    {
        return removeBudgetHit || addBudgetHit;
    }

} // namespace Dark::Physics
