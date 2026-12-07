#include <gtest/gtest.h>

#include "Core/ByteWriter.h"

#include <cstdint>
#include <string>

using namespace Dark;

TEST(ByteWriter, FieldsAreLittleEndian)
{
    ByteWriter w;
    w.u16(0x1234u);
    w.u32(0xA1B2C3D4u);
    w.i32(-2);
    w.f32(1.0f);
    w.bytes("ab", 2);
    const std::string expected("\x34\x12"
                               "\xD4\xC3\xB2\xA1"
                               "\xFE\xFF\xFF\xFF"
                               "\x00\x00\x80\x3F"
                               "ab",
                               16);
    EXPECT_EQ(w.data(), expected);
}

TEST(ByteWriter, PodArrayCopiesEveryElement)
{
    const float values[3]{ 1.0f, -2.0f, 0.5f };
    ByteWriter w;
    w.podArray(values, 3);
    ASSERT_EQ(w.data().size(), sizeof(values));
    ByteWriter fields;
    for (float v : values)
        fields.f32(v);
    EXPECT_EQ(w.data(), fields.data());
}
