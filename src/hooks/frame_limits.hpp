#pragma once
#include <Windows.h>

#include <spdlog/logger.h>

namespace frame_limits {
    void install(HMODULE engine, spdlog::logger &log);
} // namespace frame_limits
