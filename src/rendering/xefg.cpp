#include "rendering/xefg.hpp"

#include <cmath>
#include <cstring>

#include <algorithm>
#include <bit>
#include <chrono>
#include <filesystem>
#include <safetyhook.hpp>
#include <wrl/client.h>
#include <xell/xell_d3d12.h>
#include <xess_fg/xefg_swapchain_d3d12.h>

namespace {
    // XeFG 1.3.1.78 creates its two 2560-byte root-constant buffers in UAV
    // state. The first interpolation reads one as a CBV without a transition
    // (D3D12 error 538). COMMON permits either first use and buffer decay.
    // Only intercept this build's CreatePlacedResource argument setup; never
    // change the device's methods or the states of the game's textures.
    void initial_state(SafetyHookContext &ctx) {
        const auto &desc = *reinterpret_cast<const D3D12_RESOURCE_DESC *>(ctx.r9);
        if (ctx.rdx == D3D12_RESOURCE_STATE_UNORDERED_ACCESS &&
            desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && desc.Width == 2560 &&
            desc.Flags == D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS &&
            desc.Layout == D3D12_TEXTURE_LAYOUT_ROW_MAJOR && desc.Format == DXGI_FORMAT_UNKNOWN)
            ctx.rdx = D3D12_RESOURCE_STATE_COMMON;
    }

    void fix_constants(HMODULE fg, spdlog::logger &log) {
        auto       *base = reinterpret_cast<BYTE *>(fg);
        const auto *dos  = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        const auto *nt   = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
        if (nt->FileHeader.TimeDateStamp != 0x69cb0f4d ||
            nt->OptionalHeader.SizeOfImage != 0x15ed000)
            return;
        // R9 = resource descriptor, EDX = initial state before the stack store.
        constexpr BYTE expected[] {0x89, 0x54, 0x24, 0x20, 0x4d, 0x8b, 0xc6, 0x48,
                                   0x8b, 0xd6, 0x48, 0x8b, 0xcf, 0x48, 0x8b, 0xc3,
                                   0xff, 0x15, 0xa5, 0x29, 0x40, 0x01};
        auto          *site = base + 0x1e0665;
        if (std::memcmp(site, expected, sizeof expected))
            return;
        // The runtime stays loaded for the lifetime of the process.
        static auto *hook = new SafetyHookMid(safetyhook::create_mid(site, initial_state));
        if (!*hook)
            log.warn("XeFG: could not apply the constant buffer state fix");
        else
            log.info("XeFG: applied the 1.3.1.78 constant buffer state fix");
    }

    struct Api {
        decltype(&xellD3D12CreateContext)                  createLatency {};
        decltype(&xellDestroyContext)                      destroyLatency {};
        decltype(&xellSetSleepMode)                        setSleepMode {};
        decltype(&xellSleep)                               sleep {};
        decltype(&xellAddMarkerData)                       mark {};
        decltype(&xefgSwapChainD3D12CreateContext)         create {};
        decltype(&xefgSwapChainSetLatencyReduction)        connect {};
        decltype(&xefgSwapChainD3D12InitFromSwapChainDesc) init {};
        decltype(&xefgSwapChainD3D12GetSwapChainPtr)       getChain {};
        decltype(&xefgSwapChainSetEnabled)                 enable {};
        decltype(&xefgSwapChainSetUiCompositionState)      composition {};
        decltype(&xefgSwapChainSetPresentId)               presentId {};
        decltype(&xefgSwapChainD3D12TagFrameResource)      tag {};
        decltype(&xefgSwapChainTagFrameConstants)          constants {};
        decltype(&xefgSwapChainDestroy)                    destroy {};
    };

    template<typename T>
    bool resolve(HMODULE dll, const char *name, T &function, spdlog::logger &log) {
        function = std::bit_cast<T>(GetProcAddress(dll, name));
        if (!function)
            log.warn("XeFG: missing export {}.", name);
        return function != nullptr;
    }

    Api  api;
    bool load(spdlog::logger &log) {
        if (api.create)
            return true;
        wchar_t    path[32768];
        const auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
        if (!length || length >= std::size(path))
            return false;
        const auto      directory = std::filesystem::path(path).parent_path();
        constexpr DWORD flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
        auto            ll = LoadLibraryExW((directory / L"libxell.dll").c_str(), nullptr, flags);
        auto fg = ll ? LoadLibraryExW((directory / L"libxess_fg.dll").c_str(), nullptr, flags)
                     : nullptr;
        Api  candidate;
        if (!fg)
            log.warn("XeFG: could not load {} ({}).",
                     ll ? "libxess_fg.dll" : "libxell.dll",
                     GetLastError());
        if (!fg || !resolve(ll, "xellD3D12CreateContext", candidate.createLatency, log) ||
            !resolve(ll, "xellDestroyContext", candidate.destroyLatency, log) ||
            !resolve(ll, "xellSetSleepMode", candidate.setSleepMode, log) ||
            !resolve(ll, "xellSleep", candidate.sleep, log) ||
            !resolve(ll, "xellAddMarkerData", candidate.mark, log) ||
            !resolve(fg, "xefgSwapChainD3D12CreateContext", candidate.create, log) ||
            !resolve(fg, "xefgSwapChainSetLatencyReduction", candidate.connect, log) ||
            !resolve(fg, "xefgSwapChainD3D12InitFromSwapChainDesc", candidate.init, log) ||
            !resolve(fg, "xefgSwapChainD3D12GetSwapChainPtr", candidate.getChain, log) ||
            !resolve(fg, "xefgSwapChainSetEnabled", candidate.enable, log) ||
            !resolve(fg, "xefgSwapChainSetPresentId", candidate.presentId, log) ||
            !resolve(fg, "xefgSwapChainD3D12TagFrameResource", candidate.tag, log) ||
            !resolve(fg, "xefgSwapChainTagFrameConstants", candidate.constants, log) ||
            !resolve(fg, "xefgSwapChainDestroy", candidate.destroy, log)) {
            if (fg)
                FreeLibrary(fg);
            if (ll)
                FreeLibrary(ll);
            return false;
        }
        // An older runtime without UI composition can still interpolate the backbuffer.
        resolve(fg, "xefgSwapChainSetUiCompositionState", candidate.composition, log);
        // Keep both modules loaded while DXGI clients may hold references to a proxy.
        fix_constants(fg, log);
        api = candidate;
        return true;
    }

    xell_context_handle_t   latency {};
    xefg_swapchain_handle_t context {};
    uint32_t                frame {};
    enum class Phase { inactive, idle, simulation, rendering, presenting };
    Phase                                 phase {};
    spdlog::logger                       *logger {};
    ID3D12Device                         *owner {};
    ID3D12CommandQueue                   *presentQueue {};
    unsigned                              configuredCap {}, requestedCap {};
    std::chrono::steady_clock::time_point retryAt {};
    bool                                  enabled {}, prepared {};
    bool                                  composing {}, hudless {};
    xefg_swapchain_2d_t                   displaySize {};
    int                                   lastFailure {};

    bool check_frame(int result, const char *operation) {
        if (result < 0 && lastFailure != result) {
            lastFailure = result;
            logger->warn("XeFG: {} failed ({}).", operation, result);
        }
        return result >= 0;
    }

    void mark(xell_latency_marker_type_t marker) {
        check_frame(api.mark(latency, frame, marker), "XeLL marker");
    }
} // namespace

bool xefg::create(IDXGIFactory               *factory,
                  ID3D12CommandQueue         *queue,
                  const DXGI_SWAP_CHAIN_DESC &source,
                  IDXGISwapChain            **chain,
                  spdlog::logger             &log) {
    if (context || latency || !factory || !queue || !source.OutputWindow || !chain ||
        queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT || !load(log))
        return false;

    Microsoft::WRL::ComPtr<IDXGIFactory2> factory2;
    Microsoft::WRL::ComPtr<ID3D12Device>  device;
    if (FAILED(factory->QueryInterface(IID_PPV_ARGS(&factory2))) ||
        FAILED(queue->GetDevice(IID_PPV_ARGS(&device))))
        return false;
    const auto           &mode = source.BufferDesc;
    DXGI_SWAP_CHAIN_DESC1 desc {};
    desc.Width       = mode.Width;
    desc.Height      = mode.Height;
    desc.Format      = mode.Format;
    desc.SampleDesc  = source.SampleDesc;
    desc.BufferUsage = source.BufferUsage;
    desc.BufferCount = source.BufferCount;
    desc.Scaling     = DXGI_SCALING_STRETCH;
    desc.SwapEffect  = source.SwapEffect;
    desc.Flags       = source.Flags;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC fullscreen {mode.RefreshRate,
                                                mode.ScanlineOrdering,
                                                mode.Scaling,
                                                source.Windowed};
    const auto                      check = [&](int result, const char *operation) {
        if (result < 0)
            log.warn("XeFG: {} failed ({}).", operation, result);
        return result >= 0;
    };
    xell_sleep_params_t sleep {};
    sleep.bLowLatencyMode = 1;
    xefg_swapchain_d3d12_init_params_t params {};
    params.initFlags             = XEFG_SWAPCHAIN_INIT_FLAG_INVERTED_DEPTH;
    params.maxInterpolatedFrames = 1;
    params.uiMode                = XEFG_SWAPCHAIN_UI_MODE_AUTO;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> proxy;
    if (!check(api.createLatency(device.Get(), &latency), "XeLL create") || !latency ||
        !check(api.setSleepMode(latency, &sleep), "XeLL sleep mode") ||
        !check(api.create(device.Get(), &context), "create") || !context ||
        !check(api.connect(context, latency), "connect XeLL") ||
        !check(api.init(context,
                        source.OutputWindow,
                        &desc,
                        &fullscreen,
                        queue,
                        factory2.Get(),
                        &params),
               "init") ||
        !check(api.enable(context, 0), "disable") ||
        !check(api.getChain(context, IID_PPV_ARGS(&proxy)), "get swapchain") || !proxy) {
        proxy.Reset();
        destroy();
        return false;
    }
    *chain       = proxy.Detach();
    logger       = &log;
    owner        = device.Get();
    presentQueue = queue; // Borrowed for the swapchain's lifetime.
    phase        = Phase::idle;
    log.info("XeFG: DX12 swapchain created with XeLL. Interpolation disabled.");
    return true;
}

void xefg::destroy() {
    phase         = Phase::inactive;
    frame         = 0;
    logger        = nullptr;
    owner         = nullptr;
    presentQueue  = nullptr;
    configuredCap = requestedCap = 0;
    retryAt                      = {};
    enabled = prepared = false;
    composing = hudless = false;
    lastFailure         = 0;
    // A retained proxy may still use XeLL. Never destroy its dependency first.
    if (context && api.destroy(context) < 0)
        return;
    context = nullptr;
    if (latency && api.destroyLatency(latency) >= 0)
        latency = nullptr;
}

void xefg::disable() {
    prepared = false;
    if (enabled && check_frame(api.enable(context, 0), "disable"))
        enabled = false;
}

void xefg::pause() {
    disable();
    // Resize may discard a tagged frame. Do not reuse its ID or tags.
    if (phase == Phase::rendering) {
        mark(XELL_RENDERSUBMIT_END);
        phase = Phase::idle;
    }
}

bool xefg::update_cap(unsigned outputFps) {
    if (!presentQueue || !latency)
        return false;
    if (configuredCap != outputFps) {
        if (requestedCap == outputFps && std::chrono::steady_clock::now() < retryAt)
            return false;
        requestedCap = outputFps;
        // As in FCP, change XeLL's interval only after draining the present
        // queue. XeLL counts output frames, including interpolated presents.
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        xell_sleep_params_t                 params {};
        params.bLowLatencyMode = 1;
        params.minimumIntervalUs =
            outputFps ? static_cast<uint32_t>(std::lround(1'000'000. / outputFps)) : 0;
        if (SUCCEEDED(owner->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) &&
            SUCCEEDED(presentQueue->Signal(fence.Get(), 1)) &&
            SUCCEEDED(fence->SetEventOnCompletion(1, nullptr)) &&
            api.setSleepMode(latency, &params) >= 0) {
            configuredCap = outputFps;
            logger->info("XeLL: {} FPS output cap ({} us)", outputFps, params.minimumIntervalUs);
        } else {
            retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            logger->warn("XeLL: could not change cap to {} FPS, previous cap {}",
                         outputFps,
                         configuredCap);
        }
    }
    return configuredCap && configuredCap == outputFps;
}

void xefg::begin_frame() {
    if (phase != Phase::idle)
        return;
    if (++frame == 0)
        ++frame;
    check_frame(api.sleep(latency, frame), "XeLL sleep");
    mark(XELL_SIMULATION_START);
    phase = Phase::simulation;
}

void xefg::begin_render() {
    begin_frame();
    if (phase != Phase::simulation)
        return;
    mark(XELL_SIMULATION_END);
    mark(XELL_RENDERSUBMIT_START);
    phase = Phase::rendering;
}

bool xefg::prepare(const upscale::Frame &f, const fsr_fg::Camera &camera, spdlog::logger &) {
    begin_render();
    if (phase != Phase::rendering || prepared)
        return false;
    const auto skip = [] {
        disable();
        return false;
    };
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (!f.commands || !f.depth || !f.motion || !f.width || !f.height || f.width > f.outputWidth ||
        f.height > f.outputHeight || !f.invertedDepth || !f.lowResMotion || f.jitteredMotion ||
        !std::isfinite(f.deltaMs) || !std::isfinite(f.jitterX) || !std::isfinite(f.jitterY) ||
        !std::isfinite(f.motionScaleX) || !std::isfinite(f.motionScaleY) ||
        camera.projection[0] <= 0 || camera.projection[5] <= 0 || !camera.view[15] ||
        FAILED(f.commands->GetDevice(IID_PPV_ARGS(&device))) || device.Get() != owner)
        return skip();

    xefg_swapchain_frame_constant_data_t data {};
    // Legion multiplies column vectors. XeFG consumes row vectors.
    for (unsigned i = 0; i < 16; ++i) {
        if (!std::isfinite(camera.view[i]) || !std::isfinite(camera.projection[i]))
            return skip();
        const unsigned j         = i % 4 * 4 + i / 4;
        data.viewMatrix[j]       = camera.view[i];
        data.projectionMatrix[j] = camera.projection[i];
    }
    // Rebuild translation from the camera origin rather than adding it to a
    // view that may already be in world space. Jitter is supplied separately.
    for (unsigned row = 0; row < 3; ++row) {
        double translation = 0;
        for (unsigned axis = 0; axis < 3; ++axis)
            translation -= double(camera.view[row * 4 + axis]) * camera.position[axis];
        data.viewMatrix[12 + row] = float(translation);
        if (!std::isfinite(data.viewMatrix[12 + row]))
            return skip();
    }
    data.projectionMatrix[8] = data.projectionMatrix[9] = 0;

    data.jitterOffsetX      = std::clamp(f.jitterX, -.5f, .5f);
    data.jitterOffsetY      = std::clamp(f.jitterY, -.5f, .5f);
    data.motionVectorScaleX = f.motionScaleX;
    data.motionVectorScaleY = f.motionScaleY;
    data.resetHistory       = !enabled || f.reset || f.deltaMs > 250.f;
    // Resolve-to-resolve time includes the previous proxy Present wait.
    // Let XeFG derive pacing rather than feeding that delay back to it.
    data.frameRenderTime = 0.f;

    // The engine can recycle both textures before Present. Let XeFG record
    // its copies on this list while both inputs are still readable.
    const auto tag = [&](xefg_swapchain_resource_type_t type, ID3D12Resource *texture) {
        const auto desc = texture->GetDesc();
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count != 1 ||
            desc.Width < f.width || desc.Height < f.height)
            return false;
        xefg_swapchain_d3d12_resource_data_t resource {};
        resource.type          = type;
        resource.validity      = XEFG_SWAPCHAIN_RV_ONLY_NOW;
        resource.resourceSize  = {f.width, f.height};
        resource.incomingState = f.inputState;
        resource.pResource     = texture;
        return check_frame(api.tag(context, f.commands, frame, &resource),
                           type == XEFG_SWAPCHAIN_RES_DEPTH ? "tag depth" : "tag motion");
    };
    if (!enabled)
        enabled = check_frame(api.enable(context, 1), "enable");
    if (!enabled || !tag(XEFG_SWAPCHAIN_RES_DEPTH, f.depth) ||
        !tag(XEFG_SWAPCHAIN_RES_MOTION_VECTOR, f.motion) ||
        !check_frame(api.constants(context, frame, &data), "tag constants"))
        return skip();
    displaySize = {f.outputWidth, f.outputHeight};
    hudless     = false;
    prepared    = true;
    return true;
}

bool xefg::set_hudless(ID3D12Resource *color, spdlog::logger &) {
    if (phase != Phase::rendering || !prepared || !color || hudless || !api.composition)
        return false;
    const auto                           desc = color->GetDesc();
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1 ||
        desc.SampleDesc.Count != 1 || desc.Width != displaySize.x || desc.Height != displaySize.y ||
        (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) ||
        (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
        FAILED(color->GetDevice(IID_PPV_ARGS(&device))) || device.Get() != owner)
        return false;

    // The capture survives Present, so XeFG needs no command list for an immediate copy.
    xefg_swapchain_d3d12_resource_data_t resource {};
    resource.type          = XEFG_SWAPCHAIN_RES_HUDLESS_COLOR;
    resource.validity      = XEFG_SWAPCHAIN_RV_UNTIL_NEXT_PRESENT;
    resource.resourceSize  = displaySize;
    resource.incomingState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    resource.pResource     = color;
    if (!check_frame(api.tag(context, nullptr, frame, &resource), "tag HUDless color"))
        return false;
    if (!composing &&
        !check_frame(api.composition(context, XEFG_SWAPCHAIN_UI_COMPOSITION_STATE_ENABLED),
                     "enable UI composition"))
        return false;
    composing = hudless = true;
    return true;
}

void xefg::before_present() {
    begin_render();
    if (phase != Phase::rendering)
        return;
    // Composition persists across presents, but the optional color tag does not.
    if (prepared && composing && !hudless) {
        if (check_frame(api.composition(context, XEFG_SWAPCHAIN_UI_COMPOSITION_STATE_DISABLED),
                        "disable UI composition"))
            composing = false;
        else
            disable();
    }
    if (!check_frame(api.presentId(context, frame), "present ID") || !prepared)
        disable();
    mark(XELL_RENDERSUBMIT_END);
    mark(XELL_PRESENT_START);
    phase = Phase::presenting;
}

void xefg::after_present() {
    if (phase != Phase::presenting)
        return;
    mark(XELL_PRESENT_END);
    phase    = Phase::idle;
    prepared = false;
}
