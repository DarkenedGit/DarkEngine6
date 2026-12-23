#pragma once

#include "Assets/AssetHandle.h"
#include "Math/Color.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace Dark
{

    enum class ImageFormat : uint8_t
    {
        RGBA8   = 0,
        R32F    = 1,
        RGBA32F = 2,
    };

    // CPU pixels. No D3D12. type = AssetType::Texture2D (v1 enum).
    class Image : public Asset
    {
    public:
        Image();
        Image(Image&& other) noexcept;
        Image& operator=(Image&& other) noexcept;
        Image(const Image&)            = delete;
        Image& operator=(const Image&) = delete;

        bool createFromFile(const std::filesystem::path& path);
        bool createFromMemory(const void* bytes, size_t byteCount);
        bool createSolidColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255);
        bool createSoftCircle(uint32_t size = 64);
        bool createSoftStreak(uint32_t size = 64);
        bool createFromRGBA(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t rowPitchBytes);
        bool createFromR32Float(const float* samples, uint32_t width, uint32_t height, uint32_t rowPitchBytes);
        bool createFromHdrFile(const std::filesystem::path& path);
        bool createFromHdrMemory(const void* bytes, size_t byteCount);
        bool createFromRgba32f(const float* rgba, uint32_t width, uint32_t height, uint32_t rowPitchBytes);

        bool valid() const;
        uint32_t width() const { return m_width; }
        uint32_t height() const { return m_height; }
        uint32_t rowPitchBytes() const { return m_rowPitch; }
        ImageFormat format() const { return m_format; }
        const uint8_t* pixels() const { return m_pixels.empty() ? nullptr : m_pixels.data(); }
        uint32_t bytesPerPixel() const { return m_format == ImageFormat::RGBA32F ? 16u : 4u; }

        Color::ColorSpace colorSpace() const;
        bool              colorSpaceWasDefaulted() const;
        void              setColorSpace(Color::ColorSpace space);
        // Claims an unset color space. Returns true when this image already has `space`
        // or when this call stored it. Returns false when a different space is already set.
        bool tryClaimColorSpace(Color::ColorSpace space);

    private:
        static constexpr uint16_t kColorSpaceDefaultedBit = 1u << 8;

        static uint16_t packColorSpace(Color::ColorSpace space, bool defaulted);
        void            storeColorSpace(Color::ColorSpace space, bool defaulted);
        bool            setPixels(const void* data, uint32_t width, uint32_t height, uint32_t rowPitchBytes, ImageFormat format, uint32_t bytesPerPixel);

        std::vector<uint8_t>   m_pixels;
        uint32_t               m_width    = 0;
        uint32_t               m_height   = 0;
        uint32_t               m_rowPitch = 0;
        ImageFormat            m_format   = ImageFormat::RGBA8;
        std::atomic<uint16_t>  m_colorSpaceState{ packColorSpace(Color::ColorSpace::Unknown, true) };
    };

    // WIC decodes into RGBA8 at the size the file header declares, so a small file can ask for any
    // allocation; a failed allocation terminates with exceptions off. 16384 is D3D12's Texture2D
    // side limit; the byte budget is 8192 x 8192 RGBA8.
    inline constexpr uint32_t kMaxImageSide        = 16384;
    inline constexpr uint64_t kMaxImageDecodeBytes = 256ull * 1024ull * 1024ull;

    // True when width x height x bytesPerPixel is non-empty and within both caps. The size is
    // computed in 64 bits; outRowPitch and outBytes are set only on success.
    constexpr bool imageDecodeSizeAllowed(uint32_t width, uint32_t height, uint32_t bytesPerPixel, uint32_t& outRowPitch, uint64_t& outBytes)
    {
        if (width == 0 || height == 0 || bytesPerPixel == 0 || width > kMaxImageSide || height > kMaxImageSide)
            return false;
        const uint64_t pitch = static_cast<uint64_t>(width) * bytesPerPixel;
        const uint64_t bytes = pitch * height;
        if (pitch > UINT32_MAX || bytes > kMaxImageDecodeBytes)
            return false;
        outRowPitch = static_cast<uint32_t>(pitch);
        outBytes    = bytes;
        return true;
    }

    // Writes 8-bit RGBA rows as a PNG (WIC). Creates the parent folder. rowPitchBytes >= width * 4.
    bool writeRgbaPng(const std::filesystem::path& path, const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t rowPitchBytes);

} // namespace Dark
