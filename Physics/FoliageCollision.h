#pragma once

#include "Physics/PhysicsIds.h"
#include "Terrain/FoliageFile.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace Dark::Terrain
{
    class TerrainGrid;
}

namespace Dark::Physics
{
    class PhysicsWorld;

    constexpr uint32_t kMaxLiveFoliageBodies    = 2048u;
    constexpr float    kFoliageBodyRadiusM      = 64.0f;
    constexpr float    kFoliageBodyRebuildM     = 8.0f;
    // Destroy/create budget per syncFoliageCollision call so a full swap does not hitch one frame.
    constexpr uint32_t kFoliageBodyOpsPerFrame  = 64u;

    struct FoliageCollisionSet
    {
        std::vector<PhysicsBodyId>                   bodies;
        std::unordered_map<uint64_t, PhysicsBodyId>  live;
        float                      anchorX         = 0.0f;
        float                      anchorZ         = 0.0f;
        uint64_t                   sourceStamp     = 0;
        bool                       built           = false;
        bool                       rebuildPending  = false;
        bool                       invalidLogged   = false;
    };

    // Identifying hash of a record's pose, kind and scale. Used as the live-set key.
    uint64_t foliageRecordKey(const Terrain::FoliageRecord& rec);

    // Keys in live but not desired are appended to outRemove. Desired keys not in live
    // are appended to outAdd in first-seen desired order, each key at most once.
    void diffFoliageBodyKeys(
        const uint64_t* liveKeys,
        uint32_t liveCount,
        const uint64_t* desiredKeys,
        uint32_t desiredCount,
        std::vector<uint64_t>& outRemove,
        std::vector<uint64_t>& outAdd);

    // Tree and rock records inside kFoliageBodyRadiusM, nearest first, at most kMaxLiveFoliageBodies.
    // *qualified (optional) is the count before the cap. Returns how many indices were written.
    uint32_t selectFoliageBodies(
        const Terrain::FoliageRecord* records,
        uint32_t count,
        float playerX,
        float playerZ,
        uint32_t* outIndices,
        uint32_t outCapacity,
        uint32_t* qualified);

    // editorFoliage non-null: that list, and only records whose tile isResident.
    // null: walk residentFoliage. No bodies when the world is not valid (logs once).
    void syncFoliageCollision(
        PhysicsWorld& world,
        FoliageCollisionSet& set,
        const Terrain::TerrainGrid& grid,
        const std::vector<Terrain::FoliageRecord>* editorFoliage,
        float playerX,
        float playerZ);

    void destroyFoliageCollision(PhysicsWorld& world, FoliageCollisionSet& set);

    enum class FoliageAddDecision : uint8_t;
    FoliageAddDecision foliageAddDecision(bool fillOk, bool createdOk, bool emplaced);
    bool foliageAddConsumesOp(FoliageAddDecision decision);
    bool foliageBudgetPending(bool removeBudgetHit, bool addBudgetHit);

} // namespace Dark::Physics

#include "Physics/FoliageCollisionLogic.h"
