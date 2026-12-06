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
        // True once the command can never apply again, for example because its entity was deleted.
        virtual bool dead() const { return false; }
        // Short name for the Edit menu.
        virtual const char* label() const { return "Edit"; }
    };

    class UndoStack
    {
    public:
        static constexpr int kDefaultCapacity = 256;

        // The oldest entry is dropped once the undo history holds `capacity` entries.
        explicit UndoStack(int capacity = kDefaultCapacity);

        // A new edit invalidates the redo history.
        void push(std::unique_ptr<EditorCommand> command);
        // Dead commands at the top are discarded first, so a stale entry never blocks the ones under it.
        bool undo();
        bool redo();
        void clear();
        void dropDead();
        int  depth() const;
        int  redoDepth() const;
        int  capacity() const { return m_capacity; }
        bool canUndo() const;
        bool canRedo() const;

        EditorCommand* undoTop() const;
        EditorCommand* redoTop() const;

    private:
        int                                         m_capacity = kDefaultCapacity;
        std::vector<std::unique_ptr<EditorCommand>> m_undo;
        std::vector<std::unique_ptr<EditorCommand>> m_redo;
    };

} // namespace Dark
