#pragma once

#include <Windows.h>

#include <spdlog/logger.h>

namespace startup_cursor {
    bool install(HMODULE engine, spdlog::logger &log);
    bool update(ULONGLONG start, bool splash, spdlog::logger &log);
} // namespace startup_cursor
