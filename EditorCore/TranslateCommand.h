#pragma once

#include "ECS/Entity.h"
#include "EditorCore/UndoStack.h"
#include "Math/Vector3f.h"

namespace Dark
{

    class World;

    class TranslateCommand : public EditorCommand
    {
    public:
        TranslateCommand(World& world, Entity entity, const Math::Vector3f& before, const Math::Vector3f& after);

        bool undo() override;
        bool redo() override;
        Entity entity() const override;
        bool dead() const override;
        const char* label() const override { return "Move"; }

    private:
        bool write(const Math::Vector3f& position);

        World*         m_world = nullptr;
        Entity         m_entity{};
        Math::Vector3f m_before{};
        Math::Vector3f m_after{};
    };

} // namespace Dark
