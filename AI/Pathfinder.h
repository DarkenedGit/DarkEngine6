#pragma once

#include "AI/PathClusters.h"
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

    enum class PathClusterMode : uint8_t
    {
        // The whole-trip fine search runs first and its result is returned whenever it finds a path. A trip longer
        // than kPathClusterFromCells cells whose fine search fails then gets the cluster search.
        Auto,
        // Cluster search first, then the fine search if it cannot route (tests, comparisons).
        Force,
        // Fine search only.
        Off,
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
        PathClusterMode    clusterMode = PathClusterMode::Auto;
    };

    // Expansion budget per cell of straight-line (octile) trip length.
    inline constexpr int kPathExpansionsPerCell = 128;
    // Hard ceiling on expansions for one search, whatever the trip length.
    inline constexpr int kPathMaxExpansions = 1 << 17;
    // Trips longer than this many cells use a weighted heuristic so detours stay inside the budget.
    inline constexpr int kPathWeightedFromCells = 96;
    inline constexpr float kPathLongTripWeight = 1.3f;
    // Fine searches that refine one coarse leg are capped at this many expansions per octile cell of the leg
    // (at least kPathLegMinExpansions); all legs of one trip share kPathMaxExpansions.
    inline constexpr int kPathLegMinExpansions = 1024;
    inline constexpr int kPathLegMaxExpansions = 1 << 14;
    // A refined cluster path is string-pulled over at most this many cells at a time, which bounds the
    // line-of-sight work on paths of thousands of cells.
    inline constexpr int kPathStringPullWindow = 64;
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
            m_clusters.reset();
        }
        // Not thread-safe: searches reuse per-pathfinder scratch buffers.
        bool find(const PathRequest& req, PathResult& out);
        // Fine cells expanded by the last request: the sum over its legs when the cluster search found the path,
        // otherwise the whole-trip fine search. 0 when the request never reached a search.
        int lastExpanded() const
        {
            return m_lastExpanded;
        }
        // Expansions of the whole-trip fine search that failed before the cluster search ran (0 when none did).
        int lastFailedFineExpanded() const
        {
            return m_lastFailedFine;
        }
        // True when the last path came from the cluster search and its leg refinements.
        bool lastUsedClusters() const
        {
            return m_lastUsedClusters;
        }
        // Builds or refreshes the whole cluster graph, edges included, now (bake or a loading screen can pay for it)
        // instead of on the first long trip.
        void prepareClusters()
        {
            if (m_walk)
                m_clusters.prepare(*m_walk);
        }
        const PathClusterGraph& clusters() const
        {
            return m_clusters;
        }

    private:
        bool blockedByAgent(int cx, int cz, const PathRequest& req, int startCx, int startCz) const;
        bool snapDest(const PathRequest& req, int startCx, int startCz, int& dx, int& dz) const;
        bool destInCube(float x, float z) const;
        bool search(int sx, int sz, int dx, int dz, const PathRequest& req, std::vector<int>& cells);
        // One A* run from (sx,sz) to (dx,dz). The agent at (agentSx,agentSz) never blocks its own cell.
        bool searchCore(int sx, int sz, int dx, int dz, const PathRequest& req, int agentSx, int agentSz, float weight, int cap, std::vector<int>& cells);
        bool findViaClusters(const PathRequest& req, int sx, int sz, int dx, int dz, PathResult& out);
        // window > 0 keeps each pulled segment at most that many cells long.
        void stringPull(const std::vector<int>& cells, PathResult& out, int window = 0) const;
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
        bool                  m_lastUsedClusters = false;
        int                   m_lastFailedFine   = 0;
        PathClusterGraph      m_clusters;
        std::vector<int>      m_waypoints;
        std::vector<int>      m_leg;
    };
} // namespace Dark::AI
