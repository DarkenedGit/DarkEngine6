#include "Core/AtomicFile.h"

#include "Core/Log.h"

#include <algorithm>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Dark
{
    namespace
    {
        bool isReparsePoint(const std::wstring& text)
        {
            if (text.empty())
                return false;
            const DWORD attrs = GetFileAttributesW(text.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES)
                return false;
            return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        }
    } // namespace

    bool atomicPathHasReparsePoint(const std::filesystem::path& path)
    {
        const std::wstring dstText = path.wstring();
        return isReparsePoint(path.parent_path().wstring()) || isReparsePoint(dstText) || isReparsePoint(dstText + L".tmp");
    }

    AtomicWriteResult writeFileAtomic(const std::filesystem::path& path, std::string_view bytes)
    {
        if (path.empty())
            return AtomicWriteResult::PathInvalid;

        std::error_code ec;
        const auto      parent = path.parent_path();
        if (!parent.empty())
        {
            std::filesystem::create_directories(parent, ec);
            if (ec)
            {
                DE_LOG_ERROR("AtomicFile: cannot create {}", parent.string());
                return AtomicWriteResult::OpenFailed;
            }
        }

        if (atomicPathHasReparsePoint(path))
        {
            DE_LOG_ERROR("AtomicFile: refusing reparse point");
            return AtomicWriteResult::PathInvalid;
        }

        const std::wstring dstText = path.wstring();
        const std::wstring tmpText = dstText + L".tmp";
        HANDLE file = CreateFileW(tmpText.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            DE_LOG_ERROR("AtomicFile: CreateFile failed ({})", GetLastError());
            return AtomicWriteResult::OpenFailed;
        }

        size_t written = 0;
        while (written < bytes.size())
        {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - written, 1u << 20));
            DWORD       got   = 0;
            if (!WriteFile(file, bytes.data() + written, chunk, &got, nullptr) || got != chunk)
            {
                DE_LOG_ERROR("AtomicFile: WriteFile failed ({})", GetLastError());
                CloseHandle(file);
                DeleteFileW(tmpText.c_str());
                return AtomicWriteResult::WriteFailed;
            }
            written += got;
        }

        if (!FlushFileBuffers(file))
        {
            DE_LOG_ERROR("AtomicFile: FlushFileBuffers failed ({})", GetLastError());
            CloseHandle(file);
            DeleteFileW(tmpText.c_str());
            return AtomicWriteResult::FlushFailed;
        }
        CloseHandle(file);

        if (!MoveFileExW(tmpText.c_str(), dstText.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DE_LOG_ERROR("AtomicFile: MoveFileEx failed ({})", GetLastError());
            DeleteFileW(tmpText.c_str());
            return AtomicWriteResult::RenameFailed;
        }
        return AtomicWriteResult::Ok;
    }

} // namespace Dark
