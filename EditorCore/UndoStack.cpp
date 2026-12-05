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

    int UndoStack::depth() const
    {
        return static_cast<int>(m_undo.size());
    }

} // namespace Dark
