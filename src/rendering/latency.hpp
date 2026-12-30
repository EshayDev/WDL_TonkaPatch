#pragma once

#include <Windows.h>

namespace spdlog {
    class logger;
}

namespace latency {
    // Install once for the supported DX12 renderer. Both options are independent.
    bool install(HMODULE renderer, bool lowLatency, bool vrr, spdlog::logger &log, DWORD stamp);
} // namespace latency
