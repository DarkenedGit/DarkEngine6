#include "AI/PathClusters.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <queue>

namespace Dark::AI
{
    namespace
    {
        constexpr float kStraight = 1.0f;
        constexpr float kDiag     = 1.41421356f;
        constexpr float kFar      = 1.0e30f;
        constexpr float kReached  = 1.0e29f;
        // A border run shorter than this gets one crossing in the middle; longer runs get one at each end.
        constexpr int kShortRun = 6;
        // A run at least this long also gets a crossing in the middle.
        constexpr int kLongRun = 12;

        float octile(int ax, int az, int bx, int bz)
        {
            const int dx = std::abs(ax - bx);
            const int dz = std::abs(az - bz);
            const int mn = dx < dz ? dx : dz;
            const int mx = dx > dz ? dx : dz;
            return static_cast<float>(mn) * kDiag + static_cast<float>(mx - mn) * kStraight;
        }

        // Flat slot in the cluster's kPathClusterCells square. Edge clusters are smaller than that square;
        // the stride stays the full side so the slot still matches the stack arrays.
        int clusterLocal(int x, int z, int x0, int z0)
        {
            return (z - z0) * kPathClusterCells + (x - x0);
        }

        int clusterLocalCell(int cell, int cellsX, int x0, int z0)
        {
            return clusterLocal(cell % cellsX, cell / cellsX, x0, z0);
        }

        using MinQueue = std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<std::pair<float, int>>>;
    } // namespace

    void PathClusterGraph::reset()
    {
        *this = PathClusterGraph{};
    }

    int PathClusterGraph::clusterOf(int cell) const
    {
        if (m_cellsX <= 0)
            return -1;
        return ((cell / m_cellsX) / kPathClusterCells) * m_clustersX + (cell % m_cellsX) / kPathClusterCells;
    }

    void PathClusterGraph::clusterBox(int cluster, int& x0, int& z0, int& x1, int& z1) const
    {
        x0 = (cluster % m_clustersX) * kPathClusterCells;
        z0 = (cluster / m_clustersX) * kPathClusterCells;
        x1 = std::min(x0 + kPathClusterCells, m_cellsX);
        z1 = std::min(z0 + kPathClusterCells, m_cellsZ);
    }

    uint64_t PathClusterGraph::signature(const Walkability& walk, int cluster) const
    {
        int x0, z0, x1, z1;
        clusterBox(cluster, x0, z0, x1, z1);
        uint64_t h = 1469598103934665603ull;
        auto mix   = [&h](uint32_t v) {
            h ^= v;
            h *= 1099511628211ull;
        };
        for (int z = z0; z < z1; ++z)
        {
            for (int x = x0; x < x1; ++x)
            {
                const float y = walk.heightMap()->heightAtWorld(walk.cellCenterX(x), walk.cellCenterZ(z));
                uint32_t    bits = 0;
                std::memcpy(&bits, &y, sizeof(bits));
                mix(bits);
                mix(walk.walkable(x, z) ? 1u : 0u);
            }
        }
        return h;
    }

    void PathClusterGraph::invalidateCells(int minCx, int minCz, int maxCx, int maxCz)
    {
        if (!m_built)
            return;
        const int cx0 = std::max(0, std::min(minCx, maxCx)) / kPathClusterCells;
        const int cz0 = std::max(0, std::min(minCz, maxCz)) / kPathClusterCells;
        const int cx1 = std::min(std::max(minCx, maxCx), m_cellsX - 1) / kPathClusterCells;
        const int cz1 = std::min(std::max(minCz, maxCz), m_cellsZ - 1) / kPathClusterCells;
        for (int cz = cz0; cz <= cz1; ++cz)
        {
            for (int cx = cx0; cx <= cx1; ++cx)
                m_dirty[static_cast<size_t>(cz * m_clustersX + cx)] = 1;
        }
    }

    void PathClusterGraph::sync(const Walkability& walk)
    {
        m_lastRebuilt = 0;
        if (!walk.valid())
        {
            reset();
            return;
        }
        const bool sameGrid = m_built && m_walk == &walk && m_cellsX == walk.cellsX() && m_cellsZ == walk.cellsZ() && m_cellSize == walk.cellSize() && m_maxClimb == walk.maxClimb();
        if (!sameGrid)
        {
            reset();
            m_cellsX    = walk.cellsX();
            m_cellsZ    = walk.cellsZ();
            m_clustersX = (m_cellsX + kPathClusterCells - 1) / kPathClusterCells;
            m_clustersZ = (m_cellsZ + kPathClusterCells - 1) / kPathClusterCells;
            m_walk      = &walk;
            m_cellSize  = walk.cellSize();
            m_maxClimb  = walk.maxClimb();
            const size_t n = static_cast<size_t>(m_clustersX) * static_cast<size_t>(m_clustersZ);
            m_clusters.assign(n, Cluster{});
            m_sig.assign(n, 0);
            m_dirty.assign(n, 1);
            m_east.assign(n, {});
            m_south.assign(n, {});
            m_built = true;
        }
        else if (m_serial != walk.bakeSerial())
        {
            for (int c = 0; c < clusterCount(); ++c)
            {
                if (signature(walk, c) != m_sig[static_cast<size_t>(c)])
                    m_dirty[static_cast<size_t>(c)] = 1;
            }
        }
        m_serial = walk.bakeSerial();
        rebuildDirty(walk);
    }

    void PathClusterGraph::prepare(const Walkability& walk)
    {
        sync(walk);
        if (!m_built)
            return;
        for (int c = 0; c < clusterCount(); ++c)
        {
            if (!m_clusters[static_cast<size_t>(c)].edgesReady)
                buildEdges(walk, c);
        }
    }

    int PathClusterGraph::pendingEdgeClusters() const
    {
        int pending = 0;
        for (const Cluster& cl : m_clusters)
            pending += cl.edgesReady ? 0 : 1;
        return pending;
    }

    void PathClusterGraph::rebuildDirty(const Walkability& walk)
    {
        const int cxN = m_clustersX;
        const int czN = m_clustersZ;
        const int n   = clusterCount();
        auto      dirty = [&](int c) { return m_dirty[static_cast<size_t>(c)] != 0; };
        bool      any   = false;
        for (int c = 0; c < n && !any; ++c)
            any = dirty(c);
        if (!any)
            return;

        std::vector<uint8_t> affected(static_cast<size_t>(n), 0);
        for (int cz = 0; cz < czN; ++cz)
        {
            for (int cx = 0; cx < cxN; ++cx)
            {
                const int c = cz * cxN + cx;
                if (cx + 1 < cxN && (dirty(c) || dirty(c + 1)))
                {
                    findBorder(walk, c, true, m_east[static_cast<size_t>(c)]);
                    affected[static_cast<size_t>(c)] = affected[static_cast<size_t>(c + 1)] = 1;
                }
                if (cz + 1 < czN && (dirty(c) || dirty(c + cxN)))
                {
                    findBorder(walk, c, false, m_south[static_cast<size_t>(c)]);
                    affected[static_cast<size_t>(c)] = affected[static_cast<size_t>(c + cxN)] = 1;
                }
                if (dirty(c))
                    affected[static_cast<size_t>(c)] = 1;
            }
        }
        for (int c = 0; c < n; ++c)
        {
            if (affected[static_cast<size_t>(c)])
                buildNodes(c);
        }
        finalizeLinks();
        m_lastRebuilt = static_cast<int>(std::count(affected.begin(), affected.end(), static_cast<uint8_t>(1)));
        for (int c = 0; c < n; ++c)
        {
            if (dirty(c))
            {
                m_sig[static_cast<size_t>(c)]   = signature(walk, c);
                m_dirty[static_cast<size_t>(c)] = 0;
            }
        }
    }

    void PathClusterGraph::findBorder(const Walkability& walk, int cluster, bool east, std::vector<CellPair>& out) const
    {
        out.clear();
        int x0, z0, x1, z1;
        clusterBox(cluster, x0, z0, x1, z1);
        const int from = east ? z0 : x0;
        const int to   = east ? z1 : x1;
        auto      cellA = [&](int t) { return east ? t * m_cellsX + (x1 - 1) : (z1 - 1) * m_cellsX + t; };
        auto      cellB = [&](int t) { return east ? t * m_cellsX + x1 : z1 * m_cellsX + t; };
        auto      open  = [&](int t) {
            return east ? walk.edgeOk(x1 - 1, t, x1, t) : walk.edgeOk(t, z1 - 1, t, z1);
        };
        auto emit = [&](int t) { out.emplace_back(cellA(t), cellB(t)); };
        int  t    = from;
        while (t < to)
        {
            if (!open(t))
            {
                ++t;
                continue;
            }
            const int first = t;
            while (t < to && open(t))
                ++t;
            const int last = t - 1;
            const int len  = last - first + 1;
            if (len < kShortRun)
            {
                emit(first + len / 2);
                continue;
            }
            emit(first);
            if (len >= kLongRun)
                emit(first + len / 2);
            emit(last);
        }
    }

    void PathClusterGraph::buildNodes(int cluster)
    {
        Cluster& cl = m_clusters[static_cast<size_t>(cluster)];
        cl.nodes.clear();
        const int cx = cluster % m_clustersX;
        const int cz = cluster / m_clustersX;
        auto      add = [&](int cell, int other, int otherCluster) {
            Node nd;
            nd.cell        = cell;
            nd.linkCell    = other;
            nd.linkCluster = otherCluster;
            cl.nodes.push_back(nd);
        };
        if (cx > 0)
        {
            for (const CellPair& p : m_east[static_cast<size_t>(cluster - 1)])
                add(p.second, p.first, cluster - 1);
        }
        if (cx + 1 < m_clustersX)
        {
            for (const CellPair& p : m_east[static_cast<size_t>(cluster)])
                add(p.first, p.second, cluster + 1);
        }
        if (cz > 0)
        {
            for (const CellPair& p : m_south[static_cast<size_t>(cluster - m_clustersX)])
                add(p.second, p.first, cluster - m_clustersX);
        }
        if (cz + 1 < m_clustersZ)
        {
            for (const CellPair& p : m_south[static_cast<size_t>(cluster)])
                add(p.first, p.second, cluster + m_clustersX);
        }
        cl.edges.assign(cl.nodes.size(), {});
        cl.edgesReady = false;
    }

    void PathClusterGraph::finalizeLinks()
    {
        const int n = clusterCount();
        m_base.assign(static_cast<size_t>(n) + 1, 0);
        for (int c = 0; c < n; ++c)
            m_base[static_cast<size_t>(c) + 1] = m_base[static_cast<size_t>(c)] + static_cast<int>(m_clusters[static_cast<size_t>(c)].nodes.size());
        m_totalNodes = m_base[static_cast<size_t>(n)];
        m_nodeCluster.assign(static_cast<size_t>(m_totalNodes), 0);
        m_nodeCell.assign(static_cast<size_t>(m_totalNodes), 0);
        for (int c = 0; c < n; ++c)
        {
            Cluster& cl = m_clusters[static_cast<size_t>(c)];
            for (size_t i = 0; i < cl.nodes.size(); ++i)
            {
                Node& nd                                                 = cl.nodes[i];
                const size_t id                                          = static_cast<size_t>(m_base[static_cast<size_t>(c)]) + i;
                m_nodeCluster[id]                                        = c;
                m_nodeCell[id]                                           = nd.cell;
                const std::vector<Node>& other = m_clusters[static_cast<size_t>(nd.linkCluster)].nodes;
                nd.linkLocal                                             = -1;
                for (size_t j = 0; j < other.size(); ++j)
                {
                    if (other[j].cell == nd.linkCell && other[j].linkCluster == c)
                    {
                        nd.linkLocal = static_cast<int>(j);
                        break;
                    }
                }
            }
        }
        const size_t slots = static_cast<size_t>(m_totalNodes) + 1;
        if (m_seen.size() != slots)
        {
            m_g.assign(slots, 0.0f);
            m_parent.assign(slots, -1);
            m_seen.assign(slots, 0u);
            m_closed.assign(slots, 0u);
            m_goalCost.assign(slots, 0.0f);
            m_goalSeen.assign(slots, 0u);
            m_gen = 0;
        }
    }

    void PathClusterGraph::boxDijkstra(const Walkability& walk, int cluster, int srcCell, const uint8_t* targets, int targetCount, const uint8_t* edgeMask, float* dist)
    {
        int x0, z0, x1, z1;
        clusterBox(cluster, x0, z0, x1, z1);
        for (int i = 0; i < kBoxCells; ++i)
            dist[i] = kFar;
        auto local = [&](int x, int z) { return clusterLocal(x, z, x0, z0); };
        const int sx = srcCell % m_cellsX;
        const int sz = srcCell / m_cellsX;
        MinQueue  open;
        dist[local(sx, sz)] = 0.0f;
        open.emplace(0.0f, local(sx, sz));
        int       remaining = targetCount;
        const int kDx[8]    = { 1, -1, 0, 0, 1, 1, -1, -1 };
        const int kDz[8]    = { 0, 0, 1, -1, 1, -1, 1, -1 };
        while (!open.empty())
        {
            const auto top = open.top();
            open.pop();
            if (top.first > dist[top.second])
                continue;
            if (targets && targets[top.second] && --remaining <= 0)
                break;
            const int x = x0 + top.second % kPathClusterCells;
            const int z = z0 + top.second / kPathClusterCells;
            for (int d = 0; d < 8; ++d)
            {
                const int nx = x + kDx[d];
                const int nz = z + kDz[d];
                if (nx < x0 || nz < z0 || nx >= x1 || nz >= z1)
                    continue;
                if (edgeMask ? (edgeMask[top.second] & (1u << d)) == 0 : !walk.edgeOk(x, z, nx, nz))
                    continue;
                const float nd = top.first + (kDx[d] != 0 && kDz[d] != 0 ? kDiag : kStraight);
                const int   nl = local(nx, nz);
                if (nd < dist[nl])
                {
                    dist[nl] = nd;
                    open.emplace(nd, nl);
                }
            }
        }
    }

    // Bit d of masks[local] is set when the step from that cell in direction d stays in the cluster and passes
    // Walkability::edgeOk. Heights and walk bits are read once per cell, and the test below is edgeOk's.
    void PathClusterGraph::edgeMasks(const Walkability& walk, int cluster, uint8_t* masks) const
    {
        int x0, z0, x1, z1;
        clusterBox(cluster, x0, z0, x1, z1);
        const int kDx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 };
        const int kDz[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
        auto      local  = [&](int x, int z) { return clusterLocal(x, z, x0, z0); };
        float     height[kBoxCells];
        bool      open[kBoxCells];
        for (int i = 0; i < kBoxCells; ++i)
        {
            masks[i]  = 0;
            height[i] = 0.0f;
            open[i]   = false;
        }
        for (int z = z0; z < z1; ++z)
        {
            for (int x = x0; x < x1; ++x)
            {
                const int i = local(x, z);
                open[i]     = walk.walkable(x, z);
                if (open[i])
                    height[i] = walk.heightMap()->heightAtWorld(walk.cellCenterX(x), walk.cellCenterZ(z));
            }
        }
        const float maxClimb = walk.maxClimb();
        for (int z = z0; z < z1; ++z)
        {
            for (int x = x0; x < x1; ++x)
            {
                const int i = local(x, z);
                if (!open[i])
                    continue;
                uint8_t bits = 0;
                for (int d = 0; d < 8; ++d)
                {
                    const int nx = x + kDx[d];
                    const int nz = z + kDz[d];
                    if (nx < x0 || nz < z0 || nx >= x1 || nz >= z1)
                        continue;
                    const int ni = local(nx, nz);
                    if (!open[ni])
                        continue;
                    if (kDx[d] != 0 && kDz[d] != 0 && (!open[local(nx, z)] || !open[local(x, nz)]))
                        continue;
                    if (std::fabs(height[ni] - height[i]) <= maxClimb)
                        bits = static_cast<uint8_t>(bits | (1u << d));
                }
                masks[i] = bits;
            }
        }
    }

    void PathClusterGraph::buildEdges(const Walkability& walk, int cluster)
    {
        Cluster& cl = m_clusters[static_cast<size_t>(cluster)];
        cl.edgesReady = true;
        if (cl.nodes.size() < 2)
            return;
        int x0, z0, x1, z1;
        clusterBox(cluster, x0, z0, x1, z1);
        auto local = [&](int cell) { return clusterLocalCell(cell, m_cellsX, x0, z0); };
        uint8_t targets[kBoxCells] = {};
        int     distinct           = 0;
        for (const Node& nd : cl.nodes)
        {
            uint8_t& t = targets[local(nd.cell)];
            if (!t)
                ++distinct;
            t = 1;
        }
        float   dist[kBoxCells];
        uint8_t masks[kBoxCells];
        edgeMasks(walk, cluster, masks);
        for (size_t i = 0; i < cl.nodes.size(); ++i)
        {
            boxDijkstra(walk, cluster, cl.nodes[i].cell, targets, distinct, masks, dist);
            for (size_t j = 0; j < cl.nodes.size(); ++j)
            {
                if (j == i)
                    continue;
                const float d = dist[local(cl.nodes[j].cell)];
                if (d < kReached)
                    cl.edges[i].push_back(Edge{ static_cast<int>(j), d });
            }
        }
    }

    bool PathClusterGraph::route(const Walkability& walk, int startCell, int goalCell, std::vector<int>& waypoints)
    {
        waypoints.clear();
        m_lastCoarseExpanded = 0;
        m_lastLazyEdges      = 0;
        if (!m_built || m_walk != &walk || m_totalNodes == 0)
            return false;
        const int sc = clusterOf(startCell);
        const int gc = clusterOf(goalCell);
        if (sc == gc)
            return false;

        if (++m_gen == 0)
        {
            std::fill(m_seen.begin(), m_seen.end(), 0u);
            std::fill(m_closed.begin(), m_closed.end(), 0u);
            std::fill(m_goalSeen.begin(), m_goalSeen.end(), 0u);
            m_gen = 1;
        }
        const uint32_t gen    = m_gen;
        const int      goalId = m_totalNodes;
        const int      gx     = goalCell % m_cellsX;
        const int      gz     = goalCell / m_cellsX;
        auto           gOf    = [&](int id) { return m_seen[static_cast<size_t>(id)] == gen ? m_g[static_cast<size_t>(id)] : kFar; };

        float dist[kBoxCells];
        {
            int x0, z0, x1, z1;
            clusterBox(gc, x0, z0, x1, z1);
            boxDijkstra(walk, gc, goalCell, nullptr, 0, nullptr, dist);
            auto           local = [&](int cell) { return clusterLocalCell(cell, m_cellsX, x0, z0); };
            const Cluster& cl    = m_clusters[static_cast<size_t>(gc)];
            for (size_t j = 0; j < cl.nodes.size(); ++j)
            {
                const int   cell = cl.nodes[j].cell;
                const float d    = dist[local(cell)];
                if (d < kReached)
                {
                    const size_t id    = static_cast<size_t>(m_base[static_cast<size_t>(gc)]) + j;
                    m_goalSeen[id]     = gen;
                    m_goalCost[id]     = d;
                }
            }
        }

        MinQueue open;
        {
            int x0, z0, x1, z1;
            clusterBox(sc, x0, z0, x1, z1);
            boxDijkstra(walk, sc, startCell, nullptr, 0, nullptr, dist);
            auto           local = [&](int cell) { return clusterLocalCell(cell, m_cellsX, x0, z0); };
            const Cluster& cl    = m_clusters[static_cast<size_t>(sc)];
            for (size_t j = 0; j < cl.nodes.size(); ++j)
            {
                const int   cell = cl.nodes[j].cell;
                const float d    = dist[local(cell)];
                if (d >= kReached)
                    continue;
                const int id                          = m_base[static_cast<size_t>(sc)] + static_cast<int>(j);
                m_seen[static_cast<size_t>(id)]       = gen;
                m_g[static_cast<size_t>(id)]          = d;
                m_parent[static_cast<size_t>(id)]     = -1;
                open.emplace(d + octile(cell % m_cellsX, cell / m_cellsX, gx, gz), id);
            }
        }

        auto relax = [&](int from, int to, float cost, float h) {
            const float ng = m_g[static_cast<size_t>(from)] + cost;
            if (ng >= gOf(to) || m_closed[static_cast<size_t>(to)] == gen)
                return;
            m_seen[static_cast<size_t>(to)]   = gen;
            m_g[static_cast<size_t>(to)]      = ng;
            m_parent[static_cast<size_t>(to)] = from;
            open.emplace(ng + h, to);
        };

        bool reached = false;
        while (!open.empty())
        {
            const int id = open.top().second;
            open.pop();
            if (m_closed[static_cast<size_t>(id)] == gen)
                continue;
            m_closed[static_cast<size_t>(id)] = gen;
            ++m_lastCoarseExpanded;
            if (id == goalId)
            {
                reached = true;
                break;
            }
            const int c     = m_nodeCluster[static_cast<size_t>(id)];
            const int local = id - m_base[static_cast<size_t>(c)];
            if (!m_clusters[static_cast<size_t>(c)].edgesReady)
            {
                buildEdges(walk, c);
                ++m_lastLazyEdges;
            }
            const Cluster& cl = m_clusters[static_cast<size_t>(c)];
            if (m_goalSeen[static_cast<size_t>(id)] == gen)
                relax(id, goalId, m_goalCost[static_cast<size_t>(id)], 0.0f);
            for (const Edge& e : cl.edges[static_cast<size_t>(local)])
            {
                const int to   = m_base[static_cast<size_t>(c)] + e.to;
                const int cell = m_nodeCell[static_cast<size_t>(to)];
                relax(id, to, e.cost, octile(cell % m_cellsX, cell / m_cellsX, gx, gz));
            }
            const Node& nd = cl.nodes[static_cast<size_t>(local)];
            if (nd.linkLocal >= 0)
            {
                const int to   = m_base[static_cast<size_t>(nd.linkCluster)] + nd.linkLocal;
                const int cell = m_nodeCell[static_cast<size_t>(to)];
                relax(id, to, kStraight, octile(cell % m_cellsX, cell / m_cellsX, gx, gz));
            }
        }
        if (!reached)
            return false;

        std::vector<int> ids;
        for (int at = m_parent[static_cast<size_t>(goalId)]; at >= 0; at = m_parent[static_cast<size_t>(at)])
        {
            ids.push_back(at);
            if (ids.size() > static_cast<size_t>(m_totalNodes))
                return false;
        }
        std::reverse(ids.begin(), ids.end());
        waypoints.push_back(startCell);
        for (int id : ids)
        {
            if (m_nodeCell[static_cast<size_t>(id)] != waypoints.back())
                waypoints.push_back(m_nodeCell[static_cast<size_t>(id)]);
        }
        if (goalCell != waypoints.back())
            waypoints.push_back(goalCell);
        return true;
    }
} // namespace Dark::AI
