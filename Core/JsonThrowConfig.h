#pragma once

#include <exception>

namespace Dark
{
    // Logs ex.what() and the json.hpp location, then ends the process. Never returns and never throws.
    [[noreturn]] void jsonThrow(const std::exception& ex, const char* file, int line);
} // namespace Dark

// Constraint: these macros must be defined before the first include of json.hpp in every
// translation unit (a forced include and Core/Json.h both do that). JSON_TRY_USER and
// JSON_CATCH_USER are required when the throw hook does not throw.
#ifndef JSON_THROW_USER
#define JSON_THROW_USER(exception) ::Dark::jsonThrow((exception), __FILE__, __LINE__)
#endif
#ifndef JSON_TRY_USER
#define JSON_TRY_USER if (true)
#endif
#ifndef JSON_CATCH_USER
#define JSON_CATCH_USER(exception) if (false)
#endif
