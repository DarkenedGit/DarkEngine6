#pragma once

#include <filesystem>

namespace Dark::Test
{

    // Game overlays live with the game. This tree keeps a copy under UnitTests/Fixtures/content.
    // Windows copies that tree next to the test exe. The Linux harness starts at the repo root and
    // does not. Walk up from the working directory and return the first regular file.
    inline std::filesystem::path findCheckedInContent(const std::filesystem::path& relative)
    {
        std::error_code       ec;
        std::filesystem::path dir = std::filesystem::current_path(ec);
        if (ec)
            return {};

        for (int i = 0; i < 8 && !dir.empty(); ++i)
        {
            const std::filesystem::path shipped = dir / "content" / relative;
            if (std::filesystem::is_regular_file(shipped, ec) && !ec)
                return shipped;
            ec.clear();

            const std::filesystem::path fixture = dir / "UnitTests" / "Fixtures" / "content" / relative;
            if (std::filesystem::is_regular_file(fixture, ec) && !ec)
                return fixture;
            ec.clear();

            const std::filesystem::path parent = dir.parent_path();
            if (parent == dir)
                break;
            dir = parent;
        }
        return {};
    }

} // namespace Dark::Test
