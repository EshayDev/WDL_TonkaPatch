#pragma once
#include <Windows.h>

#include <spdlog/logger.h>

#include "config/settings.hpp"
struct IDXGISwapChain;
namespace upscale {
    struct Frame;
}

namespace frames {
    void install(HMODULE          renderer,
                 DWORD            stamp,
                 spdlog::logger  &log,
                 config::Upscaler method,
                 bool             srCamera = false);
    bool collecting();
    void resolve(upscale::Frame &frame);
    void present(IDXGISwapChain *chain);
    struct Presentation {
        bool generated {}, vendor {};
    };
    Presentation after_present(unsigned cap);
    bool         vendor_latency();
    bool         fsr_swapchain();
    bool         drain_queue();
} // namespace frames
