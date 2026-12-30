#pragma once
#include <Windows.h>

#include <spdlog/logger.h>

namespace frame_limits {
    void install(HMODULE engine, DWORD stamp, spdlog::logger &log);
} // namespace frame_limits
