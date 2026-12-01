#include "Save/AtomicFile.h"

#include "Core/AtomicFile.h"
#include "Core/Log.h"

#include <algorithm>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Dark::Save
{
    SaveResult writeAtomic(const std::filesystem::path& path, std::string_view bytes)
    {
        if (path.empty())
            return SaveResult::IoOpenFailed;
        // Saves refuse every reparse point, not only the links writeFileAtomic refuses.
        if (atomicPathHasReparsePoint(path))
        {
            DE_LOG_ERROR("Save: refusing reparse point");
            return SaveResult::PathInvalid;
        }
        switch (writeFileAtomic(path, bytes))
        {
        case AtomicWriteResult::Ok:
            return SaveResult::Ok;
        case AtomicWriteResult::PathInvalid:
            return SaveResult::PathInvalid;
        case AtomicWriteResult::OpenFailed:
        case AtomicWriteResult::DirectoryFailed:
            return SaveResult::IoOpenFailed;
        case AtomicWriteResult::WriteFailed:
            return SaveResult::IoWriteFailed;
        case AtomicWriteResult::FlushFailed:
            return SaveResult::IoFlushFailed;
        case AtomicWriteResult::RenameFailed:
            return SaveResult::IoRenameFailed;
        }
        return SaveResult::IoWriteFailed;
    }

    SaveResult readCapped(const std::filesystem::path& path, std::string& out, uint64_t cap)
    {
        out.clear();
        if (path.empty())
            return SaveResult::IoReadFailed;

        if (atomicPathHasReparsePoint(path))
        {
            DE_LOG_ERROR("Save: refusing reparse point");
            return SaveResult::PathInvalid;
        }

        const std::wstring text = path.wstring();

        HANDLE file = CreateFileW(text.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            DE_LOG_ERROR("Save: open for read failed ({})", GetLastError());
            return SaveResult::IoReadFailed;
        }

        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file, &size) || size.QuadPart < 0)
        {
            CloseHandle(file);
            return SaveResult::IoReadFailed;
        }
        if (static_cast<uint64_t>(size.QuadPart) > cap)
        {
            CloseHandle(file);
            return SaveResult::TooLarge;
        }

        out.resize(static_cast<size_t>(size.QuadPart));
        size_t filled = 0;
        while (filled < out.size())
        {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - filled, 1u << 20));
            DWORD       got   = 0;
            if (!ReadFile(file, out.data() + filled, chunk, &got, nullptr))
            {
                CloseHandle(file);
                out.clear();
                return SaveResult::IoReadFailed;
            }
            if (got == 0)
                break;
            filled += got;
        }
        CloseHandle(file);
        if (filled != out.size())
        {
            out.clear();
            return SaveResult::IoReadFailed;
        }
        return SaveResult::Ok;
    }

} // namespace Dark::Save
