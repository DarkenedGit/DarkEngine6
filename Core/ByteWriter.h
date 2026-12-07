#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

namespace Dark
{
    // Builds a binary file in memory, fixed-width fields little-endian, for writeFileAtomic.
    class ByteWriter
    {
    public:
        void reserve(size_t bytes) { m_bytes.reserve(bytes); }

        void u16(uint16_t value) { put(value, 2); }
        void u32(uint32_t value) { put(value, 4); }
        void i32(int32_t value) { put(static_cast<uint32_t>(value), 4); }
        void f32(float value) { put(std::bit_cast<uint32_t>(value), 4); }
        void bytes(const void* data, size_t size) { m_bytes.append(static_cast<const char*>(data), size); }

        // Arrays of floats or packed records go in as their in-memory bytes. The file formats are
        // little-endian, so this only builds on a little-endian target.
        template <typename T> void podArray(const T* items, size_t count)
        {
            static_assert(std::endian::native == std::endian::little, "binary sidecars are little-endian");
            static_assert(std::is_trivially_copyable_v<T>);
            bytes(items, sizeof(T) * count);
        }

        const std::string& data() const { return m_bytes; }

    private:
        void put(uint32_t value, int count)
        {
            for (int i = 0; i < count; ++i)
                m_bytes.push_back(static_cast<char>((value >> (8 * i)) & 0xFFu));
        }

        std::string m_bytes;
    };

} // namespace Dark
