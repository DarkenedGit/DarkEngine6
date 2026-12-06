#include <gtest/gtest.h>

#include "EditorCore/UndoStack.h"

#include <memory>
#include <vector>

using namespace Dark;

namespace
{

    struct SeqCommand : EditorCommand
    {
        int               id        = 0;
        std::vector<int>* undone    = nullptr;
        std::vector<int>* redone    = nullptr;
        bool              allowUndo = true;
        bool              allowRedo = true;
        bool              isDead    = false;

        bool undo() override
        {
            if (undone)
                undone->push_back(id);
            return allowUndo;
        }

        bool redo() override
        {
            if (redone)
                redone->push_back(id);
            return allowRedo;
        }

        bool dead() const override { return isDead; }
    };

} // namespace

TEST(UndoStack, EmptyUndoAndRedoReturnFalse)
{
    UndoStack stack;
    EXPECT_EQ(stack.depth(), 0);
    EXPECT_FALSE(stack.undo());
    EXPECT_FALSE(stack.redo());
    EXPECT_EQ(stack.depth(), 0);
}

TEST(UndoStack, PushUndoRedo)
{
    UndoStack        stack;
    std::vector<int> undone;
    std::vector<int> redone;

    auto command    = std::make_unique<SeqCommand>();
    command->id     = 7;
    command->undone = &undone;
    command->redone = &redone;
    stack.push(std::move(command));

    EXPECT_EQ(stack.depth(), 1);
    EXPECT_TRUE(stack.undo());
    ASSERT_EQ(undone.size(), 1u);
    EXPECT_EQ(undone[0], 7);
    EXPECT_EQ(stack.depth(), 0);
    EXPECT_FALSE(stack.undo());

    EXPECT_TRUE(stack.redo());
    ASSERT_EQ(redone.size(), 1u);
    EXPECT_EQ(redone[0], 7);
    EXPECT_EQ(stack.depth(), 1);
    EXPECT_FALSE(stack.redo());
}

TEST(UndoStack, PushDropsRedo)
{
    UndoStack        stack;
    std::vector<int> undone;

    auto first    = std::make_unique<SeqCommand>();
    first->id     = 1;
    first->undone = &undone;
    stack.push(std::move(first));
    EXPECT_TRUE(stack.undo());

    auto second    = std::make_unique<SeqCommand>();
    second->id     = 2;
    second->undone = &undone;
    stack.push(std::move(second));

    EXPECT_FALSE(stack.redo());
    EXPECT_TRUE(stack.undo());
    ASSERT_EQ(undone.size(), 2u);
    EXPECT_EQ(undone.back(), 2);
}

TEST(UndoStack, ClearEmptiesBothDirections)
{
    UndoStack stack;
    stack.push(std::make_unique<SeqCommand>());
    stack.push(std::make_unique<SeqCommand>());
    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(stack.depth(), 1);

    stack.clear();
    EXPECT_EQ(stack.depth(), 0);
    EXPECT_FALSE(stack.undo());
    EXPECT_FALSE(stack.redo());
}

TEST(UndoStack, FailedUndoStaysOnStack)
{
    UndoStack        stack;
    std::vector<int> undone;
    auto             command = std::make_unique<SeqCommand>();
    command->id              = 3;
    command->undone          = &undone;
    command->allowUndo       = false;
    stack.push(std::move(command));

    EXPECT_FALSE(stack.undo());
    EXPECT_EQ(stack.depth(), 1);
    EXPECT_FALSE(stack.redo());
    ASSERT_EQ(undone.size(), 1u);
    EXPECT_EQ(undone[0], 3);
}

TEST(UndoStack, CapDropsOldest)
{
    UndoStack        stack(64);
    std::vector<int> undone;

    for (int id = 0; id < 65; ++id)
    {
        auto command    = std::make_unique<SeqCommand>();
        command->id     = id;
        command->undone = &undone;
        stack.push(std::move(command));
    }

    EXPECT_EQ(stack.depth(), 64);
    for (int i = 0; i < 64; ++i)
        EXPECT_TRUE(stack.undo());
    EXPECT_FALSE(stack.undo());

    ASSERT_EQ(undone.size(), 64u);
    for (int i = 0; i < 64; ++i)
        EXPECT_EQ(undone[static_cast<size_t>(i)], 64 - i);
}

TEST(UndoStack, DefaultCapacityIsLargerThanOneSession)
{
    UndoStack stack;
    EXPECT_EQ(stack.capacity(), UndoStack::kDefaultCapacity);
    for (int i = 0; i < UndoStack::kDefaultCapacity + 10; ++i)
        stack.push(std::make_unique<SeqCommand>());
    EXPECT_EQ(stack.depth(), UndoStack::kDefaultCapacity);
}

TEST(UndoStack, CapacityBelowOneIsOne)
{
    UndoStack stack(0);
    stack.push(std::make_unique<SeqCommand>());
    stack.push(std::make_unique<SeqCommand>());
    EXPECT_EQ(stack.depth(), 1);
}

TEST(UndoStack, RedoDepthAndAvailability)
{
    UndoStack stack;
    EXPECT_FALSE(stack.canUndo());
    EXPECT_FALSE(stack.canRedo());
    stack.push(std::make_unique<SeqCommand>());
    EXPECT_TRUE(stack.canUndo());
    EXPECT_EQ(stack.redoDepth(), 0);
    EXPECT_TRUE(stack.undo());
    EXPECT_FALSE(stack.canUndo());
    EXPECT_TRUE(stack.canRedo());
    EXPECT_EQ(stack.redoDepth(), 1);
    stack.push(std::make_unique<SeqCommand>());
    EXPECT_FALSE(stack.canRedo());
    EXPECT_EQ(stack.redoDepth(), 0);
}

TEST(UndoStack, DeadTopIsSkippedAndNeverCalled)
{
    UndoStack        stack;
    std::vector<int> undone;

    auto live    = std::make_unique<SeqCommand>();
    live->id     = 1;
    live->undone = &undone;
    stack.push(std::move(live));
    auto dead    = std::make_unique<SeqCommand>();
    dead->id     = 2;
    dead->undone = &undone;
    dead->isDead = true;
    stack.push(std::move(dead));

    EXPECT_TRUE(stack.canUndo());
    EXPECT_TRUE(stack.undo());
    ASSERT_EQ(undone.size(), 1u);
    EXPECT_EQ(undone[0], 1);
}

TEST(UndoStack, OnlyDeadCommandsMeansNothingToUndo)
{
    UndoStack stack;
    auto      dead = std::make_unique<SeqCommand>();
    dead->isDead   = true;
    stack.push(std::move(dead));
    EXPECT_FALSE(stack.canUndo());
    EXPECT_FALSE(stack.undo());
    EXPECT_EQ(stack.depth(), 0);
}

TEST(UndoStack, DefaultLabel)
{
    SeqCommand command;
    EXPECT_STREQ(command.label(), "Edit");
}
