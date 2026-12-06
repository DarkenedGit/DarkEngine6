#pragma once

#include "ECS/Entity.h"
#include "ECS/World.h"
#include "EditorCore/UndoStack.h"
#include "Math/Quaternion.h"

#include <cstring>
#include <type_traits>

namespace Dark
{

    // Equality for the no-change test. Types without operator== compare as bytes, which is only
    // valid for trivially copyable types without padding.
    template <typename T>
    bool propertyValuesEqual(const T& a, const T& b)
    {
        if constexpr (requires { a == b; })
            return a == b;
        else
        {
            static_assert(std::is_trivially_copyable_v<T>, "a property needs operator== or a trivially copyable type");
            return std::memcmp(&a, &b, sizeof(T)) == 0;
        }
    }

    // Quaternion has no operator==.
    inline bool propertyValuesEqual(const Math::Quaternion& a, const Math::Quaternion& b)
    {
        return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z;
    }

    class PropertyChangeBase : public EditorCommand
    {
    public:
        // True while the stored before and after values are equal.
        virtual bool unchanged() const = 0;
    };

    // One property of one component on one entity, with the value before and after an edit.
    // The target is the entity handle (index plus generation), so a deleted or recycled entity is detected.
    // The property is either a data member of the component or an accessor that returns the field inside it.
    template <typename Comp, typename T>
    class PropertyChange final : public PropertyChangeBase
    {
    public:
        using Member = T Comp::*;
        using Access = T* (*)(Comp&);
        // Runs after every undo and redo that wrote the value, for state derived from the property.
        using Hook = void (*)(World&, Entity);

        PropertyChange(World& world, Entity entity, Member member, const T& before, const T& after, const char* label = "Edit", Hook afterApply = nullptr) :
            m_world(&world),
            m_entity(entity),
            m_member(member),
            m_before(before),
            m_after(after),
            m_label(label),
            m_hook(afterApply)
        {
        }

        PropertyChange(World& world, Entity entity, Access access, const T& before, const T& after, const char* label = "Edit", Hook afterApply = nullptr) :
            m_world(&world),
            m_entity(entity),
            m_access(access),
            m_before(before),
            m_after(after),
            m_label(label),
            m_hook(afterApply)
        {
        }

        bool undo() override { return write(m_before); }
        bool redo() override { return write(m_after); }

        Entity      entity() const override { return m_entity; }
        const char* label() const override { return m_label; }

        // A missing entity or component makes the command a no-op for good: the editor cannot restore either yet.
        bool dead() const override { return component() == nullptr; }

        bool unchanged() const override { return propertyValuesEqual(m_before, m_after); }

        const T& before() const { return m_before; }
        const T& after() const { return m_after; }
        void     setAfter(const T& after) { m_after = after; }

    private:
        Comp* component() const
        {
            if (!m_world || !m_world->alive(m_entity))
                return nullptr;
            return m_world->template get<Comp>(m_entity);
        }

        bool write(const T& value)
        {
            Comp* comp = component();
            if (!comp)
                return false;
            T* field = m_access ? m_access(*comp) : (m_member ? &(comp->*m_member) : nullptr);
            if (!field)
                return false;
            *field = value;
            if (m_hook)
                m_hook(*m_world, m_entity);
            return true;
        }

        World*      m_world  = nullptr;
        Entity      m_entity{};
        Member      m_member = nullptr;
        Access      m_access = nullptr;
        T           m_before{};
        T           m_after{};
        const char* m_label  = "Edit";
        Hook        m_hook   = nullptr;
    };

} // namespace Dark
