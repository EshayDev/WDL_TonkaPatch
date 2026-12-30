#pragma once
#include <Windows.h>

#include <spdlog/logger.h>

namespace online_wait {
    bool install(HMODULE engine, spdlog::logger &log);
    bool update(bool finish, spdlog::logger &log);
} // namespace online_wait
