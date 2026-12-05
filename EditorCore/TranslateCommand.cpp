#include "EditorCore/TranslateCommand.h"

#include "ECS/Components.h"
#include "ECS/World.h"

namespace Dark
{

    TranslateCommand::TranslateCommand(World& world, Entity entity, const Math::Vector3f& before, const Math::Vector3f& after) :
        m_world(&world),
        m_entity(entity),
        m_before(before),
        m_after(after)
    {
    }

    bool TranslateCommand::write(const Math::Vector3f& position)
    {
        if (!m_world || !m_world->alive(m_entity))
            return false;

        TransformComponent* xf = m_world->get<TransformComponent>(m_entity);
        if (!xf)
            return false;

        xf->position = position;
        return true;
    }

    bool TranslateCommand::undo()
    {
        return write(m_before);
    }

    bool TranslateCommand::redo()
    {
        return write(m_after);
    }

    Entity TranslateCommand::entity() const
    {
        return m_entity;
    }

    bool TranslateCommand::dead() const
    {
        return m_world == nullptr || !m_world->alive(m_entity);
    }

} // namespace Dark
