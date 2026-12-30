#pragma once
#include <d3d12.h>

#include <spdlog/logger.h>

#include "config/settings.hpp"

namespace upscale {
    bool install(HMODULE          engine,
                 config::Upscaler method,
                 config::Quality  quality,
                 spdlog::logger  &log);
    struct Frame {
        config::Quality            quality {};
        ID3D12GraphicsCommandList *commands {};
        ID3D12Resource            *color {}, *depth {}, *motion {}, *output {}, *exposure {};
        D3D12_RESOURCE_STATES      inputState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        unsigned                   width {}, height {}, outputWidth {}, outputHeight {};
        float                      jitterX {}, jitterY {}, motionScaleX {1}, motionScaleY {1};
        float                      deltaMs {}, preExposure {1};
        float                      nearPlane {0.1f}, farPlane {100000.f}, verticalFov {1.f};
        bool reset {}, invertedDepth {}, hdr {}, lowResMotion {}, jitteredMotion {};
    };

    bool fsr(const Frame &frame, spdlog::logger &log);
    bool xess(const Frame &frame, spdlog::logger &log);
} // namespace upscale
