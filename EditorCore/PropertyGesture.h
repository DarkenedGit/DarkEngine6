#pragma once

#include "EditorCore/PropertyChange.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

namespace Dark
{

    // Turns the per-frame edits of one UI gesture into a single undo entry.
    //
    // A widget that reports an edit calls edited() with the value it had before the widget ran. The first
    // edit opens the gesture and records that value; later edits of the same property only move the "after"
    // value. endFrame() closes the gesture once the widget that started it is no longer the active UI item,
    // so a drag, a typing session or a click each push exactly one entry. A gesture that ends on its starting
    // value pushes nothing.
    //
    // The recorder does not own the stack and the stack must outlive it.
    class PropertyGesture
    {
    public:
        explicit PropertyGesture(UndoStack& stack) :
            m_stack(&stack)
        {
        }

        template <typename Comp, typename T>
        void edited(World& world, Entity entity, T Comp::* member, const T& before, const T& after, uint32_t activeId, const char* label = "Edit", typename PropertyChange<Comp, T>::Hook hook = nullptr)
        {
            Key key = makeKey<Comp>(entity);
            key.size = sizeof(member);
            static_assert(sizeof(member) <= sizeof(key.bytes), "member pointer too large for the gesture key");
            std::memcpy(key.bytes, &member, sizeof(member));
            record(key, activeId,
                   [&] { return std::make_unique<PropertyChange<Comp, T>>(world, entity, member, before, after, label, hook); },
                   [&](PropertyChangeBase& pending) { static_cast<PropertyChange<Comp, T>&>(pending).setAfter(after); });
        }

        template <typename Comp, typename T>
        void edited(World& world, Entity entity, T* (*access)(Comp&), const T& before, const T& after, uint32_t activeId, const char* label = "Edit", typename PropertyChange<Comp, T>::Hook hook = nullptr)
        {
            Key key = makeKey<Comp>(entity);
            key.size = sizeof(access);
            std::memcpy(key.bytes, &access, sizeof(access));
            record(key, activeId,
                   [&] { return std::make_unique<PropertyChange<Comp, T>>(world, entity, access, before, after, label, hook); },
                   [&](PropertyChangeBase& pending) { static_cast<PropertyChange<Comp, T>&>(pending).setAfter(after); });
        }

        // Two members as one gesture. A clamp that writes the sibling field stays in the same entry.
        template <typename Comp, typename T>
        void edited(World& world, Entity entity, T Comp::* first, T Comp::* second, const T& beforeFirst, const T& afterFirst,
                    const T& beforeSecond, const T& afterSecond, uint32_t activeId, const char* label = "Edit",
                    typename PropertyChangePair<Comp, T>::Hook hook = nullptr)
        {
            Key key = makeKey<Comp>(entity);
            struct PairId
            {
                T Comp::* a;
                T Comp::* b;
            };
            const PairId id{ first, second };
            static_assert(sizeof(id) <= sizeof(key.bytes), "member-pointer pair too large for the gesture key");
            key.size = sizeof(id);
            std::memcpy(key.bytes, &id, sizeof(id));
            record(key, activeId,
                   [&] {
                       return std::make_unique<PropertyChangePair<Comp, T>>(
                           world, entity, first, second, beforeFirst, afterFirst, beforeSecond, afterSecond, label, hook);
                   },
                   [&](PropertyChangeBase& pending) {
                       static_cast<PropertyChangePair<Comp, T>&>(pending).setAfter(afterFirst, afterSecond);
                   });
        }

        // Call once per frame after the UI ran. `activeId` is the UI's active item id, 0 when none.
        void endFrame(uint32_t activeId)
        {
            if (!m_pending)
                return;
            if (m_activeId == 0 || activeId != m_activeId)
                commit();
        }

        // Closes the open gesture now. Undo and redo call this first so they see the finished edit.
        void commit()
        {
            if (!m_pending)
                return;
            std::unique_ptr<PropertyChangeBase> change = std::move(m_pending);
            m_activeId                                 = 0;
            if (!change->unchanged())
                m_stack->push(std::move(change));
        }

        // Drops the open gesture without pushing it.
        void cancel()
        {
            m_pending.reset();
            m_activeId = 0;
        }

        bool open() const { return m_pending != nullptr; }

    private:
        struct Key
        {
            Entity        entity{};
            const void*   type = nullptr;
            size_t        size = 0;
            unsigned char bytes[16]{};

            bool operator==(const Key& o) const
            {
                return entity == o.entity && type == o.type && size == o.size && std::memcmp(bytes, o.bytes, sizeof(bytes)) == 0;
            }
        };

        template <typename Comp>
        struct TypeTag
        {
            static constexpr char tag = 0;
        };

        template <typename Comp>
        static Key makeKey(Entity entity)
        {
            Key key;
            key.entity = entity;
            key.type   = &TypeTag<Comp>::tag;
            return key;
        }

        template <typename Make, typename Update>
        void record(const Key& key, uint32_t activeId, Make&& make, Update&& update)
        {
            if (m_pending && !(m_key == key))
                commit();
            if (!m_pending)
            {
                m_pending  = make();
                m_key      = key;
                m_activeId = activeId;
                return;
            }
            // Same property, so the open command has this exact change type.
            update(*m_pending);
        }

        UndoStack*                          m_stack = nullptr;
        std::unique_ptr<PropertyChangeBase> m_pending;
        Key                                 m_key{};
        uint32_t                            m_activeId = 0;
    };

} // namespace Dark
