#include "EditorCore/UndoStack.h"

#include <utility>

namespace Dark
{
    namespace
    {
        constexpr int kCap = 64;
    }

    void UndoStack::push(std::unique_ptr<EditorCommand> command)
    {
        if (!command)
            return;

        m_redo.clear();
        m_undo.push_back(std::move(command));
        if (static_cast<int>(m_undo.size()) > kCap)
            m_undo.erase(m_undo.begin());
    }

    bool UndoStack::undo()
    {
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
            std::vector<std::unique_ptr<EditorCommand>> kept;
            kept.reserve(commands.size());
            for (std::unique_ptr<EditorCommand>& command : commands)
            {
                if (command && command->dead())
                    continue;
                kept.push_back(std::move(command));
            }
            commands.swap(kept);
        };
        eraseDead(m_undo);
        eraseDead(m_redo);
    }

    int UndoStack::depth() const
    {
        return static_cast<int>(m_undo.size());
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
