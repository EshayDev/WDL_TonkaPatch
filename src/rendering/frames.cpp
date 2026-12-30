#include "rendering/frames.hpp"

#include <cmath>
#include <cstring>

#include <atomic>
#include <mutex>
#include <safetyhook.hpp>
#include <wrl/client.h>

#include "rendering/dlss_fg.hpp"
#include "rendering/fsr_fg.hpp"
#include "rendering/hudless.hpp"
#include "rendering/xefg.hpp"

namespace {
    using Method = config::Upscaler;
    struct Backend {
        decltype(&dlss_fg::create)     create;
        decltype(&dlss_fg::prepare)    prepare;
        decltype(&fsr_fg::set_hudless) setHudless;
        void (*disable)(), (*pause)();
        decltype(&dlss_fg::begin_frame) beginFrame;
        void (*beginRender)(), (*before)(), (*after)();
        bool (*updateCap)(unsigned);
    };
    constexpr Backend dlss {dlss_fg::create,
                            dlss_fg::prepare,
                            dlss_fg::set_hudless,
                            dlss_fg::disable,
                            dlss_fg::pause,
                            dlss_fg::begin_frame,
                            dlss_fg::begin_render,
                            dlss_fg::before_present,
                            dlss_fg::after_present,
                            dlss_fg::update_cap};
    constexpr Backend intel {xefg::create,
                             xefg::prepare,
                             xefg::set_hudless,
                             xefg::disable,
                             xefg::pause,
                             xefg::begin_frame,
                             xefg::begin_render,
                             xefg::before_present,
                             xefg::after_present,
                             xefg::update_cap};
    struct State {
        std::shared_ptr<spdlog::logger>            log;
        SafetyHookMid                              camera, swap, resize;
        std::mutex                                 lock;
        std::atomic_bool                           generate {};
        uintptr_t                                  resume {};
        HWND                                       window {};
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
        const Backend                             *vendor {};
        bool                                       presenting {};
        bool                                       srCamera {};
        uint64_t                                   beforeCount {};
        unsigned                                   width {}, height {}, views {};
        bool                                       prepared {}, active {};
        unsigned                                   scenesInARow {};
        bool                                       sceneThisPresent {};
        fsr_fg::Camera                             view {};
    };
    State *state {};

    void viewport(SafetyHookContext &ctx) {
        if (!frames::collecting())
            return;
        auto &s = *state;
        // The engine writes the transposed projection and viewport constants
        // just before this site. Reject UI, shadow and reflection passes.
        float      size[2], projection[16], clip[2];
        const auto copy = [&](unsigned offset, auto &dest) {
            std::memcpy(dest, reinterpret_cast<const void *>(ctx.rbx + offset), sizeof dest);
        };
        copy(0x35c0, size);
        if (size[0] <= 0 || size[1] <= 0)
            return;
        copy(0xc0, projection);
        copy(0x339c, clip);
        if (!(projection[0] > 0 && projection[5] > 0 && projection[14] == -1 &&
              projection[15] == 0 && clip[0] > 0 && clip[1] > clip[0] && std::isfinite(clip[1]) &&
              std::abs(projection[11] - clip[0]) < 0.001f &&
              std::abs(projection[5] / projection[0] - size[0] / size[1]) < .01f))
            return;
        std::lock_guard guard(s.lock);
        if (size[0] != s.width || size[1] != s.height)
            return;
        ++s.views;
        s.view = {clip[0], clip[1], 2.f * std::atan(1.f / projection[5]), 1.f};
        float view[16];
        copy(0x110, view);
        std::memcpy(s.view.view, view, sizeof view);
        std::memcpy(s.view.projection, projection, sizeof projection);
        copy(0x336c, s.view.position);
        for (int i = 0; i < 3; ++i) {
            s.view.right[i]   = view[i];
            s.view.up[i]      = view[4 + i];
            s.view.forward[i] = -view[8 + i];
        }
    }

    void swapchain(SafetyHookContext &ctx) {
        auto       &s     = *state;
        auto       *queue = reinterpret_cast<ID3D12CommandQueue *>(ctx.rdx);
        const auto *desc  = reinterpret_cast<const DXGI_SWAP_CHAIN_DESC *>(ctx.r8);
        if (!queue || !desc)
            return;
        std::lock_guard guard(s.lock);
        if (s.window || !desc->OutputWindow ||
            queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
            return;
        s.queue = queue;
        if (!s.generate || !desc->Windowed)
            return;
        // At 777872B R8 = rsp+80. The displaced LEA would set R9 to rsp+78.
        // Skip the original COM call only when the replacement succeeds.
        auto          **slot = reinterpret_cast<IDXGISwapChain **>(ctx.r8 - sizeof(void *));
        IDXGISwapChain *replacement {};
        const auto      create = s.vendor ? s.vendor->create : fsr_fg::create;
        if (create(reinterpret_cast<IDXGIFactory *>(ctx.rcx), queue, *desc, &replacement, *s.log) &&
            replacement) {
            s.window = desc->OutputWindow;
            if (s.vendor)
                s.vendor->beginFrame();
            *slot   = replacement;
            ctx.rax = S_OK;
            ctx.rip = s.resume;
        } else {
            s.generate = false;
            s.log->warn("Frame generation unavailable. Keeping the game swapchain.");
        }
    }

    void resize(SafetyHookContext &) {
        auto           &s = *state;
        std::lock_guard guard(s.lock);
        if (s.window) {
            if (s.vendor)
                s.vendor->pause();
            else
                fsr_fg::pause(*s.log);
            hudless::reset();
            s.prepared = s.active = s.sceneThisPresent = false;
            s.scenesInARow                             = 0;
            s.views = s.width = s.height = 0;
        }
    }
} // namespace

void frames::install(
    HMODULE renderer, DWORD stamp, spdlog::logger &log, config::Upscaler method, bool srCamera) {
    const bool     generate = method != Method::Off;
    auto          *base = reinterpret_cast<BYTE *>(renderer) + (stamp == 0x613a3c4f ? 0 : 0x2890);
    constexpr BYTE camera[] {0xe8, 0x9e, 0xc4, 0xf6, 0xff, 0x48, 0x8b, 0x86, 0xc8, 0, 0, 0};
    constexpr BYTE swap[] {0x48, 0x8b, 0x4b, 0x10, 0x48, 0x8b, 0x93, 0xc8, 0,    0,
                           0,    0x48, 0x8b, 1,    0x4c, 0x8d, 0x84, 0x24, 0x80, 0,
                           0,    0,    0x4c, 0x8d, 0x4c, 0x24, 0x78, 0xff, 0x50, 0x50};
    constexpr BYTE resizeBytes[] {0x44, 0x89, 0x54, 0x24, 0x20, 0xff, 0x57, 0x68, 0x89, 0xc7};
    if (state || std::memcmp(base + 0x73c8e7d, camera, sizeof camera) ||
        std::memcmp(base + 0x7778715, swap, sizeof swap) ||
        std::memcmp(base + 0x77794c9, resizeBytes, sizeof resizeBytes)) {
        log.warn("Unknown FG sites. Keeping native presentation.");
        return;
    }
    state           = new State;
    state->srCamera = srCamera;
    state->vendor   = method == Method::DLSS ? &dlss : method == Method::XeSS ? &intel : nullptr;
    state->log      = log.clone("frames");
    state->resume   = reinterpret_cast<uintptr_t>(base + 0x7778733);
    state->camera   = safetyhook::create_mid(base + 0x73c8e82, viewport);
    if (generate)
        state->resize = safetyhook::create_mid(base + 0x77794c9, resize);
    state->generate = generate && state->camera && state->resize;
    state->swap     = safetyhook::create_mid(base + 0x777872b, swapchain);
    if (state->generate && state->swap)
        hudless::install(base, *state->log);
    if (!state->camera || !state->swap || (generate && !state->resize))
        log.warn("Incomplete FG hooks. Keeping native presentation.");
}

bool frames::collecting() {
    return state && (state->srCamera || state->generate);
}

void frames::resolve(upscale::Frame &frame) {
    if (!collecting())
        return;
    auto           &s = *state;
    std::lock_guard guard(s.lock);
    const bool      match = s.views == 1 && s.width == frame.width && s.height == frame.height &&
                            frame.invertedDepth && frame.lowResMotion && !frame.jitteredMotion;
    s.width               = frame.width;
    s.height              = frame.height;
    s.views               = 0;
    if (match) {
        frame.nearPlane   = s.view.nearPlane;
        frame.farPlane    = s.view.farPlane;
        frame.verticalFov = s.view.verticalFov;
        // As in FCP, require four consecutive scene frames after loading or a
        // menu. Legion can resolve more than one view in a single Present.
        constexpr unsigned scenesBeforeStart = 4;
        const bool         fresh = s.window && !s.sceneThisPresent && frame.deltaMs > 0.f &&
                                   frame.deltaMs < 250.f;
        if (fresh) {
            s.sceneThisPresent = true;
            if (s.scenesInARow < scenesBeforeStart)
                ++s.scenesInARow;
        }
        if (fresh && s.scenesInARow >= scenesBeforeStart) {
            auto input = frame;
            input.reset |= !s.active;
            if (s.vendor)
                s.vendor->beginRender();
            const auto prepare = s.vendor ? s.vendor->prepare : fsr_fg::prepare;
            s.prepared         = prepare(input, s.view, *s.log);
        }
    }
}

void frames::present(IDXGISwapChain *chain) {
    if (!state || !state->generate)
        return;
    auto           &s = *state;
    std::lock_guard guard(s.lock);
    if (s.window) {
        DXGI_SWAP_CHAIN_DESC desc {};
        if (FAILED(chain->GetDesc(&desc)) || desc.OutputWindow != s.window)
            return;
        if (!s.prepared && s.active) {
            if (s.vendor)
                s.vendor->disable();
            else
                fsr_fg::disable(*s.log);
        }
        if (!s.vendor)
            s.beforeCount = fsr_fg::generated();
        s.presenting = true;
        auto *color  = hudless::take(chain, s.queue.Get(), s.prepared);
        if (s.prepared) {
            const auto tag = s.vendor ? s.vendor->setHudless : fsr_fg::set_hudless;
            tag(color, *s.log);
        }
        if (s.vendor)
            s.vendor->before();
    }
    s.views = 0;
    if (!std::exchange(s.sceneThisPresent, false))
        s.scenesInARow = 0;
    s.active = std::exchange(s.prepared, false);
}

bool frames::vendor_latency() {
    return state && state->vendor && state->window;
}

bool frames::fsr_swapchain() {
    return state && !state->vendor && state->window;
}

bool frames::drain_queue() {
    if (!state)
        return false;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    {
        std::lock_guard guard(state->lock);
        queue = state->queue;
    }
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Microsoft::WRL::ComPtr<ID3D12Fence>  fence;
    return queue && SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&device))) &&
           SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) &&
           SUCCEEDED(queue->Signal(fence.Get(), 1)) &&
           SUCCEEDED(fence->SetEventOnCompletion(1, nullptr));
}

frames::Presentation frames::after_present(unsigned cap) {
    if (!state || !state->generate)
        return {};
    auto           &s = *state;
    std::lock_guard guard(s.lock);
    if (!std::exchange(s.presenting, false))
        return {};
    if (!s.vendor)
        return {.generated = fsr_fg::generated() > s.beforeCount};
    s.vendor->after();
    s.vendor->updateCap(cap);
    s.vendor->beginFrame();
    return {.vendor = true};
}
