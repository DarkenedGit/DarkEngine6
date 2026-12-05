#include <gtest/gtest.h>

#include "EditorCore/EditorCore.h"

TEST(EditorCoreInclude, Constant)
{
    EXPECT_EQ(1, Dark::kEditorCoreInclude);
}
