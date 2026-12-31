#pragma once

#include <d3d12.h>
#include <dxgi1_4.h>

#include <spdlog/logger.h>

namespace hudless {
    void install(HMODULE engine, spdlog::logger &log);
    void reset();
    // Consume once before real Present. The texture stays in compute-read
    // state until this swapchain slot is reused. Null means ordinary FG.
    ID3D12Resource *take(IDXGISwapChain *chain, ID3D12CommandQueue *queue, bool prepared);
} // namespace hudless
