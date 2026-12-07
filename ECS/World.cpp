#include "ECS/World.h"

namespace Dark
{
    World::World()
    {
        // Slot 0 is reserved so packed NULL_ENTITY (0) never aliases a live entity.
        m_generations.push_back(0);
    }

    Entity World::createEntity()
    {
        EntityID index;
        const bool canGrow = m_generations.size() <= kEntityIndexMask;
        if (!m_free.empty() && (m_free.size() >= kEntityMinFreeBeforeReuse || !canGrow))
        {
            index = m_free.front();
            m_free.pop_front();
        }
        else if (canGrow)
        {
            index = static_cast<EntityID>(m_generations.size());
            m_generations.push_back(0);
        }
        else
        {
            // Hard cap: return null rather than overflowing the packed layout.
            return Entity{};
        }

        return Entity{ makeEntityID(index, m_generations[index]) };
    }

    void World::destroyEntity(Entity e)
    {
        if (!alive(e))
            return;

        const EntityID id    = e.id();
        const EntityID index = entityIndex(id);

        for (auto& [cid, pool] : m_pools)
        {
            (void)cid;
            pool->remove(id);
        }

        // Bump generation so stale handles fail alive() even after the slot is reused. A slot whose
        // generation would wrap is retired, so a stale handle can never match a later entity.
        const uint32_t gen = m_generations[index];
        if (gen == kEntityGenerationMask)
        {
            m_generations[index] = kEntityRetiredGeneration;
            ++m_retiredSlots;
            return;
        }
        m_generations[index] = gen + 1u;
        m_free.push_back(index);
    }

    bool World::alive(Entity e) const
    {
        if (!e.valid())
            return false;

        const EntityID index = entityIndex(e.id());
        if (index == 0 || index >= m_generations.size())
            return false;

        const uint32_t gen = m_generations[index];
        return gen != kEntityRetiredGeneration && gen == entityGeneration(e.id());
    }

} // namespace Dark
