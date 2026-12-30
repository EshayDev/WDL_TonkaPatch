#pragma once

#include <Windows.h>

#include <spdlog/logger.h>

namespace intro {
    bool install(HMODULE engine, DWORD timestamp, spdlog::logger &log);
    bool update(bool finish, spdlog::logger &log);
} // namespace intro
