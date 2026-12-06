#pragma once

#include "AI/Walkability.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace Dark::AI
{
    // Side of a square cluster of nav cells.
    inline constexpr int kPathClusterCells = 16;
    // Auto uses this as the octile length above which a failed fine search may fall back to the cluster graph.
    inline constexpr int kPathClusterFromCells = 384;

    // Coarse graph over the nav grid. Nodes are the cells on either side of an open cluster border; an edge joins
    // the two cells of one crossing (cost 1) and two nodes of one cluster (cost of the cheapest walk inside it).
    // Every edge is a real walk on the grid, so a coarse route is always connected on the fine grid. The graph
    // can miss a link (a border crossing it did not sample), so a miss is not proof that no path exists.
    //
    // Not thread-safe: route() reuses scratch buffers.
    class PathClusterGraph
    {
    public:
        void reset();
        // Brings the graph up to date with `walk`. A new or resized grid rebuilds everything. A re-bake with the same
        // grid rebuilds only the clusters whose cells or heights changed, plus the clusters that share a border with them.
        void sync(const Walkability& walk);
        // sync() plus the intra-cluster edges of every cluster, so a later route() builds nothing lazily.
        // Costs a full graph build on a new grid; call it where a stall is acceptable (bake, load).
        void prepare(const Walkability& walk);
        // Marks clusters touching the cell box dirty; the next sync() rebuilds them and their neighbours.
        void invalidateCells(int minCx, int minCz, int maxCx, int maxCz);
        // Cells to walk through, start first and goal last. Consecutive cells in one cluster need a fine search;
        // consecutive cells in different clusters are adjacent. False when start and goal share a cluster or no coarse
        // route exists. sync() must have run for `walk`.
        bool route(const Walkability& walk, int startCell, int goalCell, std::vector<int>& waypoints);
        int  clusterOf(int cell) const;

        int clusterCount() const { return m_clustersX * m_clustersZ; }
        int nodeCount() const { return m_totalNodes; }
        // Clusters whose nodes the last sync() rebuilt; their edges are rebuilt when a search first reaches them.
        int lastRebuiltClusters() const { return m_lastRebuilt; }
        // Clusters whose intra-cluster edges the last route() had to build because a search expanded them first.
        int lastLazyEdgeClusters() const { return m_lastLazyEdges; }
        // Clusters whose intra-cluster edges are not built yet. 0 after prepare() until a re-bake dirties clusters.
        int pendingEdgeClusters() const;
        // Abstract nodes expanded by the last route().
        int lastCoarseExpanded() const { return m_lastCoarseExpanded; }

    private:
        struct Node
        {
            int cell        = 0;
            int linkCell    = 0;
            int linkCluster = -1;
            int linkLocal   = -1;
        };
        struct Edge
        {
            int   to   = 0;
            float cost = 0.0f;
        };
        struct Cluster
        {
            std::vector<Node>              nodes;
            std::vector<std::vector<Edge>> edges;
            // Intra-cluster edges are built when a search first expands a node of the cluster.
            bool                           edgesReady = false;
        };
        using CellPair = std::pair<int, int>;

        static constexpr int kBoxCells = kPathClusterCells * kPathClusterCells;

        void  rebuildDirty(const Walkability& walk);
        void  findBorder(const Walkability& walk, int cluster, bool east, std::vector<CellPair>& out) const;
        void  buildNodes(int cluster);
        void  buildEdges(const Walkability& walk, int cluster);
        void  finalizeLinks();
        void  clusterBox(int cluster, int& x0, int& z0, int& x1, int& z1) const;
        void  boxDijkstra(const Walkability& walk, int cluster, int srcCell, const uint8_t* targets, int targetCount, const uint8_t* edgeMask, float* dist);
        void  edgeMasks(const Walkability& walk, int cluster, uint8_t* masks) const;
        uint64_t signature(const Walkability& walk, int cluster) const;

        int                   m_cellsX        = 0;
        int                   m_cellsZ        = 0;
        int                   m_clustersX     = 0;
        int                   m_clustersZ     = 0;
        int                   m_totalNodes    = 0;
        int                   m_lastRebuilt   = 0;
        int                   m_lastCoarseExpanded = 0;
        int                   m_lastLazyEdges = 0;
        const Walkability*    m_walk          = nullptr;
        uint32_t              m_serial        = 0;
        float                 m_cellSize      = 0.0f;
        float                 m_maxClimb      = 0.0f;
        bool                  m_built         = false;
        std::vector<Cluster>  m_clusters;
        std::vector<uint64_t> m_sig;
        std::vector<uint8_t>  m_dirty;
        std::vector<std::vector<CellPair>> m_east;  // crossings between cluster c and c + 1 in x
        std::vector<std::vector<CellPair>> m_south; // crossings between cluster c and c + clustersX
        std::vector<int>      m_base;               // first dense node id per cluster
        std::vector<int>      m_nodeCluster;        // dense node id -> cluster
        std::vector<int>      m_nodeCell;           // dense node id -> cell

        // route() scratch, valid per node while its stamp equals m_gen.
        std::vector<float>    m_g;
        std::vector<int>      m_parent;
        std::vector<uint32_t> m_seen;
        std::vector<uint32_t> m_closed;
        std::vector<float>    m_goalCost;
        std::vector<uint32_t> m_goalSeen;
        uint32_t              m_gen = 0;
    };
} // namespace Dark::AI
