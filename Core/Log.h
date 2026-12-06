#pragma once
#include <string_view>
#include <format>
#include <filesystem>

namespace Dark
{

    enum class LogLevel
    {
        Trace,
        Info,
        Warn,
        Error,
        Fatal
    };

    enum class LogCategory
    {
        Core = 0,
        Render,
        Audio,
        Collision,
        AI,
        Input,
        Networking,
        Debug,
        Media,
        Count
    };

    class Log
    {
    public:
        using CaptureFn = void (*)(LogLevel level, LogCategory category, const char* message);

        // Opens (truncates) the log file. Default path is DarkEngine6.log next to the executable.
        static void init();
        static void init(const std::filesystem::path& filePath);
        static void shutdown();

        static std::filesystem::path filePath();

        static void setCategoryEnabled(LogCategory category, bool enabled);
        static bool isCategoryEnabled(LogCategory category);
        static void setMinLevel(LogLevel level);
        static LogLevel minLevel();
        static void resetFilters();

        static const char* levelName(LogLevel level);
        static const char* categoryName(LogCategory category);

        // Optional test hook. Invoked with the formatted message (no prefix) after filters pass.
        static void setCapture(CaptureFn fn);
        static void addCapture(CaptureFn fn);
        static void removeCapture(CaptureFn fn);

        static bool shouldLog(LogLevel level, LogCategory category);

        // The format is checked against the arguments at compile time. A runtime format string
        // would reach std::vformat, which throws std::format_error on a bad format or a
        // mismatched argument; with exceptions off that terminates instead of logging.
        template <typename... Args> static void log(LogLevel level, LogCategory category, std::format_string<Args...> fmt, Args&&... args)
        {
            if (!shouldLog(level, category))
                return;
            write(level, category, std::format(fmt, std::forward<Args>(args)...));
        }

        template <typename... Args> static void log(LogLevel level, std::format_string<Args...> fmt, Args&&... args)
        {
            log(level, LogCategory::Core, fmt, std::forward<Args>(args)...);
        }

    private:
        static void write(LogLevel level, LogCategory category, std::string_view message);
    };

    // Reports a failed DE_ASSERT: logs "Assertion failed: <cond> (<file>:<line>)" at Fatal (the log file is flushed
    // per line). Returns true when a debugger is attached, and the caller then breaks. With no debugger it ends the
    // process (exit 0xDE06) and does not return. On the main thread it first shows an error box naming the condition,
    // the location and the log file (wide APIs, so a non-ACP log path cannot throw). Other threads skip the box, so
    // a worker assert cannot stall behind a join. DE_NO_ASSERT_DIALOG skips the box (unattended runs).
    bool assertFailed(const char* condition, const char* file, int line);

    // Opens the log file on construction and closes it on destruction.
    struct LogSession
    {
        LogSession() { Log::init(); }
        ~LogSession() { Log::shutdown(); }
        LogSession(const LogSession&)            = delete;
        LogSession& operator=(const LogSession&) = delete;
    };

} // namespace Dark

// ── Convenience macros ────────────────────────────────────────────────────────
// Pass LogCategory as the first argument to tag a subsystem, e.g.
//   DE_LOG_INFO(LogCategory::Render, "PSO ready");
// Omit it to log under LogCategory::Core.
#define DE_LOG_TRACE(...) ::Dark::Log::log(::Dark::LogLevel::Trace, __VA_ARGS__)
#define DE_LOG_INFO(...) ::Dark::Log::log(::Dark::LogLevel::Info, __VA_ARGS__)
#define DE_LOG_WARN(...) ::Dark::Log::log(::Dark::LogLevel::Warn, __VA_ARGS__)
#define DE_LOG_ERROR(...) ::Dark::Log::log(::Dark::LogLevel::Error, __VA_ARGS__)
#define DE_LOG_FATAL(...) ::Dark::Log::log(::Dark::LogLevel::Fatal, __VA_ARGS__)

// __debugbreak is MSVC and clang-cl only; other compilers trap.
#if defined(_MSC_VER)
    #define DE_DEBUG_BREAK() __debugbreak()
#else
    #define DE_DEBUG_BREAK() __builtin_trap()
#endif

#if DE_ENABLE_ASSERTS
    #define DE_ASSERT(cond, ...) \
        do { if(!(cond)) { if (::Dark::assertFailed(#cond, __FILE__, __LINE__)) DE_DEBUG_BREAK(); } } while(0)
#else
    #define DE_ASSERT(cond, ...) ((void)(cond))
#endif
