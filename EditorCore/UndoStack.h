#pragma once

#include "ECS/Entity.h"

#include <memory>
#include <vector>

namespace Dark
{

    class EditorCommand
    {
    public:
        virtual ~EditorCommand() = default;
        virtual bool undo()      = 0;
        virtual bool redo()      = 0;
        virtual Entity entity() const { return {}; }
        virtual bool dead() const { return false; }
    };

    class UndoStack
    {
    public:
        void push(std::unique_ptr<EditorCommand> command);
        bool undo();
        bool redo();
        void clear();
        void dropDead();
        int  depth() const;

        EditorCommand* undoTop() const;
        EditorCommand* redoTop() const;

    private:
        std::vector<std::unique_ptr<EditorCommand>> m_undo;
        std::vector<std::unique_ptr<EditorCommand>> m_redo;
    };

} // namespace Dark
