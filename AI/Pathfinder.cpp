#include "AI/Pathfinder.h"
#include "Core/Log.h"

#include <algorithm>
#include <cmath>

namespace Dark::AI
{
    constexpr float kStraight = 1.0f;
    constexpr float kDiag     = 1.41421356f;
    constexpr float kAgentMul = 12.0f;

    namespace
    {
        // Max-heap comparator yielding the lowest f first; ties prefer the deeper (larger g) node.
        struct OpenLess
        {
            template <class T>
            bool operator()(const T& a, const T& b) const
            {
                if (a.f != b.f)
                    return a.f > b.f;
                return a.g < b.g;
            }
        };
    } // namespace

    bool Pathfinder::bind(const Walkability* walk)
    {
        m_walk = walk;
        m_clusters.reset();
        if (!m_walk || !m_walk->valid())
        {
            DE_LOG_ERROR(LogCategory::AI, "Pathfinder::bind: walkability is invalid");
            m_walk = nullptr;
            return false;
        }
        return true;
    }

    bool Pathfinder::find(const PathRequest& req, PathResult& out)
    {
        out.points.clear();
        m_lastExpanded     = 0;
        m_lastFailedFine   = 0;
        m_lastUsedClusters = false;
        if (!m_walk || !m_walk->valid())
            return false;

        int sx = 0;
        int sz = 0;
        if (!m_walk->worldToCell(req.startX, req.startZ, sx, sz) || !m_walk->walkable(sx, sz))
            return false;

        if (!m_walk->heightMap()->containsXZ(req.destX, req.destZ))
            return false;
        if (m_walk->destWet(req.destX, req.destZ) && !destInCube(req.destX, req.destZ))
            return false;

        int dx = 0;
        int dz = 0;
        if (!snapDest(req, sx, sz, dx, dz))
            return false;
        if (m_walk->island(sx, sz) != m_walk->island(dx, dz) || m_walk->island(sx, sz) == 0)
            return false;

        if (req.clusterMode == PathClusterMode::Force)
        {
            if (findViaClusters(req, sx, sz, dx, dz, out))
                return true;
            out.points.clear();
            m_lastExpanded = 0;
        }

        std::vector<int> cells;
        if (search(sx, sz, dx, dz, req, cells))
        {
            stringPull(cells, out);
            return !out.points.empty();
        }

        // Only a request the fine search could not solve reaches the cluster search, so every path the fine search
        // finds is returned unchanged. A failed cluster search leaves the fine search's failure standing.
        if (req.clusterMode == PathClusterMode::Auto && heuristic(sx, sz, dx, dz) > static_cast<float>(kPathClusterFromCells))
        {
            const int failedFine = m_lastExpanded;
            if (findViaClusters(req, sx, sz, dx, dz, out))
            {
                m_lastFailedFine = failedFine;
                return true;
            }
            out.points.clear();
            m_lastExpanded = failedFine;
        }
        return false;
    }

    bool Pathfinder::findViaClusters(const PathRequest& req, int sx, int sz, int dx, int dz, PathResult& out)
    {
        const int cellsX = m_walk->cellsX();
        m_clusters.sync(*m_walk);
        if (!m_clusters.route(*m_walk, sz * cellsX + sx, dz * cellsX + dx, m_waypoints))
            return false;

        std::vector<int> cells;
        int              budget = kPathMaxExpansions;
        int              total  = 0;
        cells.push_back(m_waypoints.front());
        for (size_t i = 1; i < m_waypoints.size(); ++i)
        {
            const int from = m_waypoints[i - 1];
            const int to   = m_waypoints[i];
            if (m_clusters.clusterOf(from) != m_clusters.clusterOf(to))
            {
                cells.push_back(to);
                continue;
            }
            const int   fx      = from % cellsX;
            const int   fz      = from / cellsX;
            const int   tx      = to % cellsX;
            const int   tz      = to / cellsX;
            const float legCap  = heuristic(fx, fz, tx, tz) * static_cast<float>(kPathExpansionsPerCell);
            int         cap     = std::clamp(static_cast<int>(legCap), kPathLegMinExpansions, kPathLegMaxExpansions);
            cap                 = std::min(cap, budget);
            const bool  found   = searchCore(fx, fz, tx, tz, req, sx, sz, 1.0f, cap, m_leg);
            total += m_lastExpanded;
            budget -= m_lastExpanded;
            if (!found || budget < 0)
            {
                m_lastExpanded = 0;
                return false;
            }
            cells.insert(cells.end(), m_leg.begin() + 1, m_leg.end());
        }
        m_lastExpanded     = total;
        m_lastUsedClusters = true;
        stringPull(cells, out, kPathStringPullWindow);
        if (out.points.empty())
        {
            m_lastUsedClusters = false;
            return false;
        }
        return true;
    }

    bool Pathfinder::destInCube(float x, float z) const
    {
        const WalkabilityDesc* d = nullptr;
        (void)d;
        // Cubes live on WalkabilityDesc; Pathfinder only sees baked cells.
        // Snap uses unwalkable cells around dest: if dest cell is unwalkable and dry, treat as cube/inflate.
        int cx = 0;
        int cz = 0;
        if (!m_walk->worldToCell(x, z, cx, cz))
            return false;
        return !m_walk->walkable(cx, cz) && !m_walk->destWet(x, z);
    }

    bool Pathfinder::snapDest(const PathRequest& req, int startCx, int startCz, int& dx, int& dz) const
    {
        if (!m_walk->worldToCell(req.destX, req.destZ, dx, dz))
            return false;
        if (m_walk->walkable(dx, dz))
            return true;
        if (m_walk->destWet(req.destX, req.destZ))
            return false;

        const int   startIsland = m_walk->island(startCx, startCz);
        const float cs          = m_walk->cellSize();
        const int   cx0         = dx;
        const int   cz0         = dz;
        int         bestCx      = -1;
        int         bestCz      = -1;
        float       bestD2      = 1.0e30f;
        auto        consider    = [&](int cx, int cz) {
            if (!m_walk->inBoundsCell(cx, cz) || !m_walk->walkable(cx, cz) || m_walk->island(cx, cz) != startIsland)
                return;
            const float ddx = m_walk->cellCenterX(cx) - req.destX;
            const float ddz = m_walk->cellCenterZ(cz) - req.destZ;
            const float d2  = ddx * ddx + ddz * ddz;
            if (d2 < bestD2)
            {
                bestD2 = d2;
                bestCx = cx;
                bestCz = cz;
            }
        };
        for (int r = 1; r <= kPathSnapRadiusCells; ++r)
        {
            // Every cell on ring r is at least (r - 1) cells from the destination point.
            const float ringMin = static_cast<float>(r - 1) * cs;
            if (bestCx >= 0 && ringMin * ringMin > bestD2)
                break;
            for (int i = -r; i <= r; ++i)
            {
                consider(cx0 + i, cz0 - r);
                consider(cx0 + i, cz0 + r);
                if (i != -r && i != r)
                {
                    consider(cx0 - r, cz0 + i);
                    consider(cx0 + r, cz0 + i);
                }
            }
        }
        if (bestCx < 0)
            return false;
        dx = bestCx;
        dz = bestCz;
        return true;
    }

    bool Pathfinder::blockedByAgent(int cx, int cz, const PathRequest& req, int startCx, int startCz) const
    {
        if (cx == startCx && cz == startCz)
            return false;
        if (!req.others || req.otherCount <= 0)
            return false;
        const float wx = m_walk->cellCenterX(cx);
        const float wz = m_walk->cellCenterZ(cz);
        const float r  = 0.8f;
        for (int i = 0; i < req.otherCount; ++i)
        {
            const float dx = wx - req.others[i].x;
            const float dz = wz - req.others[i].z;
            const float rad = req.others[i].radius + r;
            if (dx * dx + dz * dz <= rad * rad)
                return true;
        }
        return false;
    }

    float Pathfinder::heuristic(int ax, int az, int bx, int bz) const
    {
        const int dx = std::abs(ax - bx);
        const int dz = std::abs(az - bz);
        const int mn = dx < dz ? dx : dz;
        const int mx = dx > dz ? dx : dz;
        return static_cast<float>(mn) * kDiag + static_cast<float>(mx - mn) * kStraight;
    }

    float Pathfinder::stepCost(int x0, int z0, int x1, int z1, const PathRequest& req, int sx, int sz) const
    {
        const int  adx  = std::abs(x1 - x0);
        const int  adz  = std::abs(z1 - z0);
        const float base = (adx != 0 && adz != 0) ? kDiag : kStraight;
        if (blockedByAgent(x1, z1, req, sx, sz))
            return base * kAgentMul;
        return base;
    }

    bool Pathfinder::search(int sx, int sz, int dx, int dz, const PathRequest& req, std::vector<int>& cells)
    {
        const float tripCells = heuristic(sx, sz, dx, dz);
        const float w         = tripCells > static_cast<float>(kPathWeightedFromCells) ? kPathLongTripWeight : 1.0f;
        const int   minCap    = req.expansionCap > 0 ? req.expansionCap : 4096;
        const float tripCap   = tripCells * static_cast<float>(kPathExpansionsPerCell);
        int         cap       = tripCap > static_cast<float>(minCap) ? static_cast<int>(tripCap) : minCap;
        cap                   = std::min(cap, kPathMaxExpansions);
        return searchCore(sx, sz, dx, dz, req, sx, sz, w, cap, cells);
    }

    bool Pathfinder::searchCore(int sx, int sz, int dx, int dz, const PathRequest& req, int agentSx, int agentSz, float w, int cap, std::vector<int>& cells)
    {
        const int cellsX = m_walk->cellsX();
        const int cellsZ = m_walk->cellsZ();
        const int n      = cellsX * cellsZ;
        const int start  = sz * cellsX + sx;
        const int goal   = dz * cellsX + dx;

        if (m_seen.size() != static_cast<size_t>(n))
        {
            m_g.assign(static_cast<size_t>(n), 0.0f);
            m_parent.assign(static_cast<size_t>(n), -1);
            m_seen.assign(static_cast<size_t>(n), 0u);
            m_closed.assign(static_cast<size_t>(n), 0u);
            m_gen = 0;
        }
        if (++m_gen == 0)
        {
            std::fill(m_seen.begin(), m_seen.end(), 0u);
            std::fill(m_closed.begin(), m_closed.end(), 0u);
            m_gen = 1;
        }
        const uint32_t gen = m_gen;
        auto gOf = [&](int i) {
            return m_seen[static_cast<size_t>(i)] == gen ? m_g[static_cast<size_t>(i)] : 1.0e30f;
        };

        const float tripCells = heuristic(sx, sz, dx, dz);

        m_open.clear();
        m_seen[static_cast<size_t>(start)]   = gen;
        m_g[static_cast<size_t>(start)]      = 0.0f;
        m_parent[static_cast<size_t>(start)] = -1;
        m_open.push_back(OpenItem{ w * tripCells, 0.0f, start });

        const int kDx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 };
        const int kDz[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
        int       expanded = 0;
        bool      reached  = start == goal;

        while (!m_open.empty() && !reached)
        {
            std::pop_heap(m_open.begin(), m_open.end(), OpenLess{});
            const OpenItem cur = m_open.back();
            m_open.pop_back();
            if (m_closed[static_cast<size_t>(cur.i)] == gen)
                continue;
            m_closed[static_cast<size_t>(cur.i)] = gen;
            ++expanded;
            if (expanded > cap)
                break;
            if (cur.i == goal)
            {
                reached = true;
                break;
            }

            const int x = cur.i % cellsX;
            const int z = cur.i / cellsX;
            for (int d = 0; d < 8; ++d)
            {
                const int nx = x + kDx[d];
                const int nz = z + kDz[d];
                if (!m_walk->edgeOk(x, z, nx, nz))
                    continue;
                const int ni = nz * cellsX + nx;
                if (m_closed[static_cast<size_t>(ni)] == gen)
                    continue;
                const float ng = m_g[static_cast<size_t>(cur.i)] + stepCost(x, z, nx, nz, req, agentSx, agentSz);
                if (ng >= gOf(ni))
                    continue;
                m_seen[static_cast<size_t>(ni)]   = gen;
                m_g[static_cast<size_t>(ni)]      = ng;
                m_parent[static_cast<size_t>(ni)] = cur.i;
                m_open.push_back(OpenItem{ ng + w * heuristic(nx, nz, dx, dz), ng, ni });
                std::push_heap(m_open.begin(), m_open.end(), OpenLess{});
            }
        }
        m_lastExpanded = expanded;

        if (!reached)
            return false;

        cells.clear();
        int at = goal;
        while (at >= 0 && static_cast<int>(cells.size()) <= n)
        {
            cells.push_back(at);
            if (at == start)
                break;
            at = m_parent[static_cast<size_t>(at)];
        }
        if (cells.empty() || cells.back() != start)
            return false;
        std::reverse(cells.begin(), cells.end());
        return true;
    }

    void Pathfinder::stringPull(const std::vector<int>& cells, PathResult& out, int window) const
    {
        out.points.clear();
        if (cells.empty())
            return;
        const int cellsX = m_walk->cellsX();
        auto cellXZ = [&](int i, int& x, int& z) {
            x = i % cellsX;
            z = i / cellsX;
        };

        std::vector<int> keep;
        keep.push_back(cells.front());
        size_t anchor = 0;
        for (size_t i = 1; i < cells.size(); ++i)
        {
            int ax, az, ix, iz;
            cellXZ(cells[anchor], ax, az);
            cellXZ(cells[i], ix, iz);
            const bool tooLong = window > 0 && i - anchor > static_cast<size_t>(window);
            if (tooLong || !m_walk->lineOfSight(ax, az, ix, iz))
            {
                keep.push_back(cells[i - 1]);
                anchor = i - 1;
            }
        }
        keep.push_back(cells.back());

        out.points.reserve(keep.size());
        for (int i : keep)
        {
            const int cx = i % cellsX;
            const int cz = i / cellsX;
            const float x = m_walk->cellCenterX(cx);
            const float z = m_walk->cellCenterZ(cz);
            const float y = m_walk->heightMap()->heightAtWorld(x, z);
            out.points.push_back(Math::Vector3f{ x, y, z });
        }
    }
} // namespace Dark::AI
