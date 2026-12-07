#pragma once
#include "ECS/Entity.h"
#include "ECS/Component.h"
#include "ECS/Persist.h"
#include "ECS/PoolIterate.h"
#include "Core/MainThread.h"
#include <deque>
#include <unordered_map>
#include <vector>
#include <memory>
#include <cassert>
#include <cstring>
#include <utility>

namespace Dark
{

    // ─── Component storage pool ──────────────────────────────────────────────────

    struct IComponentPool
    {
        virtual ~IComponentPool()             = default;
        virtual void        remove(EntityID id) = 0;
        virtual const char* typeName() const    = 0;
        virtual uint32_t    count() const       = 0;
        virtual uint32_t    stride() const      = 0;
        virtual uint64_t    bytesUsed() const   = 0;
        virtual uint64_t    bytesCapacity() const = 0;
        virtual const PersistFns* persist() const = 0;
        // Callback must not add or remove components in this pool.
        virtual void visit(void (*fn)(EntityID id, void* component, void* user), void* user) = 0;
    };

    template <typename T> class ComponentPool : public IComponentPool
    {
    public:
        void insert(EntityID id, T comp)
        {
            assertMainThread();
            if (m_iterating != 0)
                notePoolIterateViolation();
            auto it = m_sparse.find(id);
            if (it != m_sparse.end())
            {
                // Replace in place — never push a second sparse entry for the same id.
                m_components[it->second] = std::move(comp);
                return;
            }

            m_sparse[id] = static_cast<uint32_t>(m_dense.size());
            m_dense.push_back(id);
            m_components.push_back(std::move(comp));
        }

        void remove(EntityID id) override
        {
            if (m_iterating != 0)
                notePoolIterateViolation();
            auto it = m_sparse.find(id);
            if (it == m_sparse.end())
                return;

            uint32_t idx  = it->second;
            uint32_t last = static_cast<uint32_t>(m_dense.size()) - 1;

            if (idx != last)
            {
                m_dense[idx]           = m_dense[last];
                m_components[idx]      = std::move(m_components[last]);
                m_sparse[m_dense[idx]] = idx;
            }
            m_dense.pop_back();
            m_components.pop_back();
            m_sparse.erase(it);
        }

        bool has(EntityID id) const
        {
            return m_sparse.contains(id);
        }

        T* get(EntityID id)
        {
            auto it = m_sparse.find(id);
            return it != m_sparse.end() ? &m_components[it->second] : nullptr;
        }

        // Iterate all components alongside their entity
        const std::vector<EntityID>& entities() const
        {
            return m_dense;
        }
        std::vector<T>& components()
        {
            return m_components;
        }

        const char* typeName() const override { return componentTypeName<T>(); }
        uint32_t    count() const override { return static_cast<uint32_t>(m_components.size()); }
        uint32_t    stride() const override { return static_cast<uint32_t>(sizeof(T)); }
        uint64_t    bytesUsed() const override { return static_cast<uint64_t>(m_components.size()) * sizeof(T); }
        uint64_t    bytesCapacity() const override { return static_cast<uint64_t>(m_components.capacity()) * sizeof(T); }
        const PersistFns* persist() const override { return m_persist; }
        void visit(void (*fn)(EntityID id, void* component, void* user), void* user) override
        {
            if (!fn)
                return;
            ++m_iterating;
            for (size_t i = 0; i < m_dense.size(); ++i)
                fn(m_dense[i], &m_components[i], user);
            --m_iterating;
        }

        void beginIterate() { ++m_iterating; }
        void endIterate()
        {
            if (m_iterating > 0)
                --m_iterating;
        }

        void setPersist(const PersistFns* fns) { m_persist = fns; }

    private:
        const PersistFns* m_persist = nullptr;
        uint32_t          m_iterating = 0;
        std::unordered_map<EntityID, uint32_t> m_sparse;
        std::vector<EntityID>                  m_dense;
        std::vector<T>                         m_components;
    };

    // ─── World ───────────────────────────────────────────────────────────────────

    class World
    {
    public:
        World();

        Entity createEntity();
        void   destroyEntity(Entity e);
        bool   alive(Entity e) const;
        // Slots whose generation ran out; they are never handed out again.
        uint32_t retiredSlotCount() const { return m_retiredSlots; }

        template <typename T, typename... Args> T& emplace(Entity e, Args&&... args)
        {
            assertMainThread();
            auto& pool = getOrCreatePool<T>();
            pool.insert(e.id(), T{ std::forward<Args>(args)... });
            return *pool.get(e.id());
        }

        template <typename T> void remove(Entity e)
        {
            assertMainThread();
            if (auto* pool = getPool<T>())
                pool->remove(e.id());
        }

        template <typename T> bool has(Entity e) const
        {
            const auto* pool = getPool<T>();
            return pool && pool->has(e.id());
        }

        template <typename T> T* get(Entity e)
        {
            assertMainThread();
            auto* pool = getPool<T>();
            return pool ? pool->get(e.id()) : nullptr;
        }

        template <typename Fn> void forEachPool(Fn&& fn) const
        {
            for (const auto& [cid, pool] : m_pools)
            {
                (void)cid;
                if (pool)
                    fn(*pool);
            }
        }

        template <typename Fn> void forEachPool(Fn&& fn)
        {
            for (auto& [cid, pool] : m_pools)
            {
                (void)cid;
                if (pool)
                    fn(*pool);
            }
        }

        uint32_t generation() const { return m_sceneGeneration; }
        void     bumpGeneration() { ++m_sceneGeneration; }

        // Single-component view — iterate entities that have T.
        // insert and remove on this pool while the callback runs are programmer errors.
        template <typename T, typename Fn> void each(Fn&& fn)
        {
            assertMainThread();
            auto* pool = getPool<T>();
            if (!pool)
                return;
            pool->beginIterate();
            auto& entities = pool->entities();
            auto& comps    = pool->components();
            for (size_t i = 0; i < entities.size(); ++i)
                fn(Entity{ entities[i] }, comps[i]);
            pool->endIterate();
        }

    private:
        template <typename T> ComponentPool<T>& getOrCreatePool()
        {
            const auto cid = componentID<T>();
            auto       it  = m_pools.find(cid);
            if (it == m_pools.end())
            {
                auto pool = std::make_unique<ComponentPool<T>>();
                if constexpr (requires { T::kPersist; })
                {
                    const PersistFns* fns = &T::kPersist;
                    if (fns && fns->key && fns->key[0] != '\0' && std::strcmp(fns->key, "Unnamed") != 0 && fns->capture && fns->apply)
                        pool->setPersist(fns);
                }
                ComponentPool<T>& ref = *pool;
                m_pools.emplace(cid, std::move(pool));
                return ref;
            }
            return static_cast<ComponentPool<T>&>(*it->second);
        }

        template <typename T> ComponentPool<T>* getPool()
        {
            const auto cid = componentID<T>();
            auto       it  = m_pools.find(cid);
            return it != m_pools.end() ? static_cast<ComponentPool<T>*>(it->second.get()) : nullptr;
        }

        template <typename T> const ComponentPool<T>* getPool() const
        {
            const auto cid = componentID<T>();
            auto       it  = m_pools.find(cid);
            return it != m_pools.end() ? static_cast<const ComponentPool<T>*>(it->second.get()) : nullptr;
        }

        std::unordered_map<ComponentID, std::unique_ptr<IComponentPool>> m_pools;
        std::deque<EntityID>                                             m_free;        // free slot indices (not packed ids), oldest first
        std::vector<uint32_t>                                            m_generations; // per-slot generation; index 0 reserved
        uint32_t                                                         m_retiredSlots = 0;
        uint32_t                                                         m_sceneGeneration = 1;
    };

} // namespace Dark
