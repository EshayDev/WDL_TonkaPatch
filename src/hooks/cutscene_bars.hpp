#pragma once
#include <Windows.h>

#include <spdlog/logger.h>

namespace cutscene_bars {
    bool install(HMODULE engine, DWORD stamp, spdlog::logger &log);
}
