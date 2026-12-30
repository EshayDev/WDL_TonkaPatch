#pragma once
#include <Windows.h>

#include <spdlog/logger.h>

#include "config/settings.hpp"

namespace dlss {
    bool install(HMODULE                 renderer,
                 DWORD                   stamp,
                 const config::Settings &settings,
                 spdlog::logger         &log);
}
