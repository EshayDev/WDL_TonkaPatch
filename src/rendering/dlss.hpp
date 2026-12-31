#pragma once
#include <Windows.h>

#include <spdlog/logger.h>

#include "config/settings.hpp"

namespace dlss {
    bool install(HMODULE renderer, const config::Settings &settings, spdlog::logger &log);
}
