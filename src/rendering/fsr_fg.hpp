#pragma once
#include <dxgi1_5.h>

#include "rendering/upscale.hpp"

namespace fsr_fg {
    struct Camera {
        // Physical distances (near < far), vertical FOV in radians.
        float nearPlane {}, farPlane {}, verticalFov {}, metersPerUnit {};
        float position[3] {}, right[3] {1, 0, 0}, up[3] {0, 1, 0}, forward[3] {0, 0, -1};
        float projection[16] {}, view[16] {};
    };

    // Serialize with real Presents on the game queue. On failure, use native DXGI.
    bool create(IDXGIFactory               *factory,
                ID3D12CommandQueue         *queue,
                const DXGI_SWAP_CHAIN_DESC &desc,
                IDXGISwapChain            **out,
                spdlog::logger             &log);

    // Record once per frame with depth and motion in compute-read state. Disable
    // before any real Present that has no matching prepare (not DXGI_PRESENT_TEST).
    bool     prepare(const upscale::Frame &frame, const Camera &camera, spdlog::logger &log);
    // Optional, once after successful prepare and before its real Present. Keep
    // the matching display-sized color alive in NON_PIXEL_SHADER_RESOURCE through Present.
    bool     set_hudless(ID3D12Resource *color, spdlog::logger &log);
    bool     disable(spdlog::logger &log);
    uint64_t generated();

    // Drain the game queue first. Pause before ResizeBuffers; release the game's
    // swapchain references before shutdown. Never call from DllMain.
    bool pause(spdlog::logger &log);
    void shutdown(spdlog::logger &log);
} // namespace fsr_fg
