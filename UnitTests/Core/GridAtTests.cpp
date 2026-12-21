#include <gtest/gtest.h>

#include "Core/GridAt.h"

using namespace Dark;

TEST(GridAt, NonSquareWriteLandsOnZRow)
{
    // 5 columns by 3 rows. Swapping x and z reads a different sample.
    float samples[5 * 3]     = {};
    gridAt(samples, 5, 1, 2) = 9.0f;

    EXPECT_FLOAT_EQ(samples[2 * 5 + 1], 9.0f);
    EXPECT_FLOAT_EQ(samples[1 * 5 + 2], 0.0f);

    const float* view = samples;
    EXPECT_FLOAT_EQ(gridAt(view, 5, 1, 2), 9.0f);
    EXPECT_FLOAT_EQ(gridAt(view, 5, 2, 1), 0.0f);
}

TEST(GridAt, WritesThroughTheReference)
{
    uint8_t cells[4 * 2]   = {};
    gridAt(cells, 4, 3, 1) = 1;
    EXPECT_EQ(cells[1 * 4 + 3], 1);
    EXPECT_EQ(gridAt(cells, 4, 0, 0), 0);
}
