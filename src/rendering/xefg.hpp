#pragma once
#include "rendering/fsr_fg.hpp"

namespace xefg {
    // One main swapchain. Serialize calls with its lifetime and present callbacks.
    // On failure leave the output untouched so the original DXGI path can run.
    // The frames logger must outlive the swapchain.
    bool create(IDXGIFactory               *factory,
                ID3D12CommandQueue         *queue,
                const DXGI_SWAP_CHAIN_DESC &desc,
                IDXGISwapChain            **chain,
                spdlog::logger             &log);

    // Tag transient depth and motion in compute-read state before temporal resolve.
    bool prepare(const upscale::Frame &frame, const fsr_fg::Camera &camera, spdlog::logger &log);
    // Call after prepare and before before_present. Keep display color in
    // NON_PIXEL_SHADER_RESOURCE through Present, or pass nullptr for backbuffer fallback.
    bool set_hudless(ID3D12Resource *color, spdlog::logger &log);
    void disable();
    void pause();
    void begin_frame();
    void begin_render();
    void before_present();
    void after_present();
    bool update_cap(unsigned outputFps);
    // After GPU idle and release of the application's swapchain references.
    void destroy();
} // namespace xefg
