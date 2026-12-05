#pragma once

#include "AI/Walkability.h"
#include "Math/Vector3f.h"

#include <cstdint>
#include <vector>

namespace Dark::AI
{
    struct AgentStamp
    {
        float x      = 0.0f;
        float z      = 0.0f;
        float radius = 0.8f;
    };

    struct PathRequest
    {
        float              startX     = 0.0f;
        float              startZ     = 0.0f;
        float              destX      = 0.0f;
        float              destZ      = 0.0f;
        const AgentStamp*  others     = nullptr;
        int                otherCount = 0;
        // Minimum cell expansions. The search grows this with the trip length (see
        // kPathExpansionsPerCell) up to kPathMaxExpansions.
        int                expansionCap = 4096;
    };

    // Expansion budget per cell of straight-line (octile) trip length.
    inline constexpr int kPathExpansionsPerCell = 128;
    // Hard ceiling on expansions for one search, whatever the trip length.
    inline constexpr int kPathMaxExpansions = 1 << 17;
    // Trips longer than this many cells use a weighted heuristic so detours stay inside the budget.
    inline constexpr int kPathWeightedFromCells = 96;
    inline constexpr float kPathLongTripWeight = 1.3f;
    // An unwalkable destination snaps to the nearest walkable cell within this many cells.
    inline constexpr int kPathSnapRadiusCells = 48;

    struct PathResult
    {
        std::vector<Math::Vector3f> points;
    };

    class Pathfinder
    {
    public:
        bool bind(const Walkability* walk);
        void unbind()
        {
            m_walk = nullptr;
        }
        // Not thread-safe: searches reuse per-pathfinder scratch buffers.
        bool find(const PathRequest& req, PathResult& out);
        // Cells expanded by the last search (0 when it never reached the search).
        int lastExpanded() const
        {
            return m_lastExpanded;
        }

    private:
        bool blockedByAgent(int cx, int cz, const PathRequest& req, int startCx, int startCz) const;
        bool snapDest(const PathRequest& req, int startCx, int startCz, int& dx, int& dz) const;
        bool destInCube(float x, float z) const;
        bool search(int sx, int sz, int dx, int dz, const PathRequest& req, std::vector<int>& cells);
        void stringPull(const std::vector<int>& cells, PathResult& out) const;
        float heuristic(int ax, int az, int bx, int bz) const;
        float stepCost(int x0, int z0, int x1, int z1, const PathRequest& req, int sx, int sz) const;

        struct OpenItem
        {
            float f = 0.0f;
            float g = 0.0f;
            int   i = 0;
        };

        const Walkability* m_walk = nullptr;
        // Scratch sized to the grid. g/parent are valid for a cell only while its stamp equals m_gen.
        std::vector<float>    m_g;
        std::vector<int>      m_parent;
        std::vector<uint32_t> m_seen;
        std::vector<uint32_t> m_closed;
        std::vector<OpenItem> m_open;
        uint32_t              m_gen          = 0;
        int                   m_lastExpanded = 0;
    };
} // namespace Dark::AI
