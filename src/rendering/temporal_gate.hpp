#pragma once
#include <Windows.h>

#include <spdlog/logger.h>

namespace temporal_gate {
    bool install(HMODULE renderer, spdlog::logger &log, bool replaceNgx = true);
}
