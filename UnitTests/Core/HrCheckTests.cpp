#include <gtest/gtest.h>

#include "Core/HrCheck.h"

#include <string>
#include <vector>

using namespace Dark;

namespace
{
    constexpr long kEFail = -2147467259L; // E_FAIL, 0x80004005
    constexpr long kSOk   = 0L;
    constexpr long kSFalse = 1L; // a success code: SUCCEEDED(S_FALSE)

    struct Captured
    {
        LogLevel    level    = LogLevel::Info;
        LogCategory category = LogCategory::Core;
        std::string message;
    };

    std::vector<Captured> g_captured;

    void capture(LogLevel level, LogCategory category, const char* message)
    {
        g_captured.push_back({ level, category, message ? message : "" });
    }

    class HrCheckTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            g_captured.clear();
            Log::addCapture(&capture);
        }
        void TearDown() override { Log::removeCapture(&capture); }
    };
} // namespace

TEST_F(HrCheckTest, ASuccessCodeIsNotAFailureAndLogsNothing)
{
    EXPECT_FALSE(FailedHr(kSOk, "Create thing"));
    EXPECT_FALSE(FailedHr(kSFalse, "Create thing"));
    EXPECT_TRUE(checkHr(kSOk, "Create thing"));
    EXPECT_TRUE(checkHr(kSFalse, "Create thing"));
    EXPECT_TRUE(g_captured.empty());
}

TEST_F(HrCheckTest, AFailureLogsTheCallAndTheCodeUnderRender)
{
    EXPECT_TRUE(FailedHr(kEFail, "Create thing"));
    ASSERT_EQ(g_captured.size(), 1u);
    EXPECT_EQ(g_captured[0].level, LogLevel::Error);
    EXPECT_EQ(g_captured[0].category, LogCategory::Render);
    EXPECT_EQ(g_captured[0].message, "Create thing failed (HRESULT 0x80004005)");
}

TEST_F(HrCheckTest, CheckHrIsTheOppositeAnswerWithTheSameLog)
{
    EXPECT_FALSE(checkHr(kEFail, "Map thing"));
    ASSERT_EQ(g_captured.size(), 1u);
    EXPECT_EQ(g_captured[0].category, LogCategory::Render);
    EXPECT_EQ(g_captured[0].message, "Map thing failed (HRESULT 0x80004005)");
}
