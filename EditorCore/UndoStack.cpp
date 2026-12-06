#include "EditorCore/UndoStack.h"

#include <utility>

namespace Dark
{
    namespace
    {
        using CommandList = std::vector<std::unique_ptr<EditorCommand>>;

        void dropDeadTop(CommandList& commands)
        {
            while (!commands.empty() && commands.back() && commands.back()->dead())
                commands.pop_back();
        }
    } // namespace

    UndoStack::UndoStack(int capacity) :
        m_capacity(capacity < 1 ? 1 : capacity)
    {
    }

    void UndoStack::push(std::unique_ptr<EditorCommand> command)
    {
        if (!command)
            return;

        m_redo.clear();
        m_undo.push_back(std::move(command));
        if (static_cast<int>(m_undo.size()) > m_capacity)
            m_undo.erase(m_undo.begin());
    }

    bool UndoStack::undo()
    {
        dropDeadTop(m_undo);
        if (m_undo.empty())
            return false;

        std::unique_ptr<EditorCommand> command = std::move(m_undo.back());
        m_undo.pop_back();
        if (!command->undo())
        {
            m_undo.push_back(std::move(command));
            return false;
        }

        m_redo.push_back(std::move(command));
        return true;
    }

    bool UndoStack::redo()
    {
        dropDeadTop(m_redo);
        if (m_redo.empty())
            return false;

        std::unique_ptr<EditorCommand> command = std::move(m_redo.back());
        m_redo.pop_back();
        if (!command->redo())
        {
            m_redo.push_back(std::move(command));
            return false;
        }

        m_undo.push_back(std::move(command));
        return true;
    }

    void UndoStack::clear()
    {
        m_undo.clear();
        m_redo.clear();
    }

    void UndoStack::dropDead()
    {
        auto eraseDead = [](std::vector<std::unique_ptr<EditorCommand>>& commands) {
            std::erase_if(commands, [](const std::unique_ptr<EditorCommand>& command) {
                return command && command->dead();
            });
        };
        eraseDead(m_undo);
        eraseDead(m_redo);
    }

    int UndoStack::depth() const
    {
        return static_cast<int>(m_undo.size());
    }

    int UndoStack::redoDepth() const
    {
        return static_cast<int>(m_redo.size());
    }

    bool UndoStack::canUndo() const
    {
        for (auto it = m_undo.rbegin(); it != m_undo.rend(); ++it)
        {
            if (*it && !(*it)->dead())
                return true;
        }
        return false;
    }

    bool UndoStack::canRedo() const
    {
        for (auto it = m_redo.rbegin(); it != m_redo.rend(); ++it)
        {
            if (*it && !(*it)->dead())
                return true;
        }
        return false;
    }

    EditorCommand* UndoStack::undoTop() const
    {
        if (m_undo.empty())
            return nullptr;
        return m_undo.back().get();
    }

    EditorCommand* UndoStack::redoTop() const
    {
        if (m_redo.empty())
            return nullptr;
        return m_redo.back().get();
    }

} // namespace Dark
