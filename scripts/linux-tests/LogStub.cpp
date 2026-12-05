// Linux test harness only: a minimal Core/Log implementation. Set DE_TESTS_QUIET=1 to silence it.
#include "Core/Log.h"
#include <iostream>
#include <vector>
#include <string>
#include <algorithm>
namespace Dark {
static std::vector<Log::CaptureFn> g_caps;
bool Log::shouldLog(LogLevel, LogCategory) { return true; }
void Log::addCapture(CaptureFn fn) { g_caps.push_back(fn); }
void Log::removeCapture(CaptureFn fn) { g_caps.erase(std::remove(g_caps.begin(), g_caps.end(), fn), g_caps.end()); }
void Log::setCapture(CaptureFn fn) { g_caps.clear(); if (fn) g_caps.push_back(fn); }
void Log::write(LogLevel l, LogCategory c, std::string_view message) {
    std::string m(message);
    for (auto f : g_caps) f(l, c, m.c_str());
    if (!getenv("DE_TESTS_QUIET") && !getenv("RG_QUIET"))
        std::cerr << m << '\n';
}
}
