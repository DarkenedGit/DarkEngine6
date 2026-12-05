#include <gtest/gtest.h>

#include "Render/Renderer.h"

using Dark::dredWanted;

TEST(RendererDiagnostics, DredIsOnByDefault)
{
    EXPECT_TRUE(dredWanted(0, false));
    EXPECT_TRUE(dredWanted(L'x', false));
}

TEST(RendererDiagnostics, DredZeroTurnsItOff)
{
    EXPECT_FALSE(dredWanted(L'0', false));
    EXPECT_FALSE(dredWanted(L'0', true));
}

TEST(RendererDiagnostics, DredStaysOutOfCapturesUnlessForced)
{
    EXPECT_FALSE(dredWanted(0, true));
    EXPECT_TRUE(dredWanted(L'1', true));
}
