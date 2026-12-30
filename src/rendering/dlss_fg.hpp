#pragma once

#include "rendering/fsr_fg.hpp"

namespace dlss_fg {
    bool create(IDXGIFactory               *factory,
                ID3D12CommandQueue         *queue,
                const DXGI_SWAP_CHAIN_DESC &desc,
                IDXGISwapChain            **out,
                spdlog::logger             &log);
    // Serialize on the game's render path. Tag the inputs while still in compute-read state.
    void begin_frame();
    void begin_render();
    bool prepare(const upscale::Frame &frame, const fsr_fg::Camera &camera, spdlog::logger &log);
    // Keep color in compute-read state through Present. Null clears the optional input.
    bool set_hudless(ID3D12Resource *color, spdlog::logger &log);
    void disable();
    void before_present();
    void after_present();
    bool update_cap(unsigned outputFps);
    void pause();
} // namespace dlss_fg
