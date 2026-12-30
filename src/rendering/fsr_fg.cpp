#include "rendering/fsr_fg.hpp"

#include <cmath>

#include <algorithm>
#include <dx12/ffx_api_dx12.h>
#include <ffx_api_loader.h>
#include <ffx_framegeneration.h>
#include <filesystem>
#include <numbers>
#include <wrl/client.h>

namespace fsr_fg {
    namespace {
        using Microsoft::WRL::ComPtr;

        struct State {
            ffxFunctions          api {};
            ffxContext            swap {}, effect {};
            IDXGISwapChain4      *chain {}; // Borrowed from the swap context.
            ComPtr<ID3D12Device>  device;
            DXGI_SWAP_CHAIN_DESC1 desc {};
            unsigned              flags {};
            uint64_t              id {};
            uint64_t              generated {};
            bool                  enabled {}, reset {}, failed {};
            bool                  acceptingHudless {}, hudless {}, previousHudless {};
            ffxReturnCode_t       callbackResult {FFX_API_RETURN_OK};
        };

        // Only explicit shutdown may release the presenter, never CRT detach.
        State &state() {
            static auto *instance = new State;
            return *instance;
        }

        ffxFunctions load_api(spdlog::logger &log) {
            std::wstring exe(32768, L'\0');
            const auto   length =
                GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
            if (!length || length >= exe.size())
                return {};
            exe.resize(length);
            const auto path = std::filesystem::path(exe).parent_path() / L"amd_fidelityfx_dx12.dll";
            const auto module =
                LoadLibraryExW(path.c_str(),
                               nullptr,
                               LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!module) {
                log.warn("FSR FG: cannot load amd_fidelityfx_dx12.dll ({})", GetLastError());
                return {};
            }
            ffxFunctions api {};
            ffxLoadFunctions(&api, module);
            if (!api.CreateContext || !api.DestroyContext || !api.Configure || !api.Dispatch) {
                log.warn("FSR FG: missing FidelityFX exports");
                FreeLibrary(module);
                return {};
            }
            return api;
        }

        bool ok(ffxReturnCode_t result, const char *operation, spdlog::logger &log) {
            if (result == FFX_API_RETURN_OK)
                return true;
            log.warn("FSR FG: {} failed ({})", operation, static_cast<unsigned>(result));
            return false;
        }

        // Async workloads are off: the callback runs inside the corresponding Present.
        ffxReturnCode_t interpolate(ffxDispatchDescFrameGeneration *dispatch, void *context) {
            auto &s = *static_cast<State *>(context);
            s.acceptingHudless = false;
            dispatch->reset |= s.reset || s.hudless != s.previousHudless;
            s.previousHudless = s.hudless;
            s.callbackResult = s.api.Dispatch(&s.effect, &dispatch->header);
            if (s.callbackResult == FFX_API_RETURN_OK)
                s.generated += dispatch->numGeneratedFrames;
            return s.callbackResult;
        }

        bool configure(State &s, bool enable, spdlog::logger &log, ID3D12Resource *color = nullptr) {
            ffxConfigureDescFrameGeneration config {};
            config.header.type                        = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
            config.swapChain                          = s.chain;
            config.frameID                            = s.id;
            config.frameGenerationEnabled             = enable;
            config.allowAsyncWorkloads                = false;
            config.frameGenerationCallback            = enable ? interpolate : nullptr;
            config.frameGenerationCallbackUserContext = enable ? &s : nullptr;
            config.generationRect                     = {0,
                                                         0,
                                                         static_cast<int>(s.desc.Width),
                                                         static_cast<int>(s.desc.Height)};
            if (color)
                config.HUDLessColor = ffxApiGetResourceDX12(color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
            return ok(s.api.Configure(&s.effect, &config.header), "configure", log);
        }

        bool disable_current(State &s, spdlog::logger &log) {
            s.acceptingHudless = false;
            if (!s.enabled)
                return true;
            if (!ok(s.callbackResult, "interpolate", log))
                s.failed = true;
            if (!configure(s, false, log)) {
                s.failed = true;
                return false;
            }
            s.enabled = false;
            return true;
        }

        bool ensure_effect(State &s, const upscale::Frame &frame, spdlog::logger &log) {
            DXGI_SWAP_CHAIN_DESC1 desc {};
            if (FAILED(s.chain->GetDesc1(&desc)) || desc.Width != frame.outputWidth ||
                desc.Height != frame.outputHeight)
                return false;
            unsigned flags = 0;
            if (frame.invertedDepth)
                flags |= FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
            if (!frame.lowResMotion)
                flags |= FFX_FRAMEGENERATION_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS;
            if (frame.jitteredMotion)
                flags |= FFX_FRAMEGENERATION_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION;
            // NGX HDR describes the pre-tonemap input. Until SetColorSpace1 is
            // tracked, don't guess the transfer function of 10-bit or FP16 output.
            if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
                desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
                return false;
            if (s.effect)
                return s.flags == flags && s.desc.Width == desc.Width &&
                       s.desc.Height == desc.Height && s.desc.Format == desc.Format;

            ffxCreateBackendDX12Desc backend {};
            backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
            backend.device      = s.device.Get();
            ffxCreateContextDescFrameGeneration effect {};
            effect.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, &backend.header};
            effect.flags  = flags;
            effect.displaySize = effect.maxRenderSize = {desc.Width, desc.Height};
            effect.backBufferFormat                   = ffxApiGetSurfaceFormatDX12(desc.Format);
            if (effect.backBufferFormat == FFX_API_SURFACE_FORMAT_UNKNOWN)
                return false;
            if (!ok(s.api.CreateContext(&s.effect, &effect.header, nullptr), "create effect", log) ||
                !s.effect) {
                s.failed = true;
                return false;
            }
            s.desc  = desc;
            s.flags = flags;
            log.info("FSR FG: {}x{} display, flags {:#x}", desc.Width, desc.Height, flags);
            return true;
        }
    } // namespace

    bool create(IDXGIFactory               *factory,
                ID3D12CommandQueue         *queue,
                const DXGI_SWAP_CHAIN_DESC &desc,
                IDXGISwapChain            **out,
                spdlog::logger             &log) {
        auto &s = state();
        if (!factory || !queue || !out || !desc.OutputWindow || s.swap ||
            queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
            return false;
        static const auto    api = load_api(log);
        ComPtr<ID3D12Device> device;
        if (!api.CreateContext || FAILED(queue->GetDevice(IID_PPV_ARGS(&device))))
            return false;

        auto                                                params = desc;
        ComPtr<IDXGISwapChain4>                             chain;
        ffxCreateContextDescFrameGenerationSwapChainNewDX12 swap {};
        swap.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_NEW_DX12;
        swap.swapchain   = chain.GetAddressOf();
        swap.desc        = &params;
        swap.dxgiFactory = factory;
        swap.gameQueue   = queue;
        ffxContext context {};
        if (!ok(api.CreateContext(&context, &swap.header, nullptr), "create swapchain", log) ||
            !context || !chain) {
            if (context)
                api.DestroyContext(&context, nullptr);
            return false;
        }
        s.api    = api;
        s.swap   = context;
        s.device = std::move(device);
        s.chain  = chain.Get();
        *out     = chain.Detach();
        log.info("FSR FG: created DX12 interpolation swapchain, generation off");
        return true;
    }

    bool prepare(const upscale::Frame &f, const Camera &camera, spdlog::logger &log) {
        auto &s = state();
        if (!s.swap)
            return false;
        // Configure, prepare and any rollback belong to the same real frame.
        ++s.id;
        const auto skip = [&] {
            disable_current(s, log);
            return false;
        };
        ComPtr<ID3D12Device> device;
        if (s.failed || !f.commands || !f.depth || !f.motion || !f.width || !f.height ||
            f.width > f.outputWidth || f.height > f.outputHeight ||
            !(camera.nearPlane > 0 && camera.farPlane > camera.nearPlane &&
              std::isfinite(camera.farPlane) && camera.verticalFov > 0 &&
              camera.verticalFov < std::numbers::pi_v<float> && camera.metersPerUnit > 0 &&
              std::isfinite(camera.metersPerUnit) && f.deltaMs > 0 && std::isfinite(f.deltaMs)) ||
            !std::isfinite(f.jitterX) || !std::isfinite(f.jitterY) ||
            !std::isfinite(f.motionScaleX) || !std::isfinite(f.motionScaleY) ||
            FAILED(f.commands->GetDevice(IID_PPV_ARGS(&device))) ||
            device.Get() != s.device.Get() || s.callbackResult != FFX_API_RETURN_OK)
            return skip();

        ffxDispatchDescFrameGenerationPrepareCameraInfo info {};
        info.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_CAMERAINFO;
        for (unsigned i = 0; i < 3; ++i) {
            info.cameraPosition[i] = camera.position[i];
            info.cameraUp[i]       = camera.up[i];
            info.cameraRight[i]    = camera.right[i];
            info.cameraForward[i]  = camera.forward[i];
        }
        ffxDispatchDescFrameGenerationPrepare prep {};
        prep.header      = {FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE, &info.header};
        prep.frameID     = s.id;
        prep.commandList = f.commands;
        // Legion lends compute-readable NGX inputs, not FCP's COMMON bridge textures.
        prep.depth         = ffxApiGetResourceDX12(f.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        prep.motionVectors = ffxApiGetResourceDX12(f.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        const auto &depth  = prep.depth.description;
        const auto &motion = prep.motionVectors.description;
        if (depth.format == FFX_API_SURFACE_FORMAT_UNKNOWN || depth.width < f.width ||
            depth.height < f.height || motion.format == FFX_API_SURFACE_FORMAT_UNKNOWN ||
            motion.width < (f.lowResMotion ? f.width : f.outputWidth) ||
            motion.height < (f.lowResMotion ? f.height : f.outputHeight) ||
            !ensure_effect(s, f, log))
            return skip();

        s.reset                = !s.enabled || f.reset || f.deltaMs > 250.f;
        prep.renderSize        = {f.width, f.height};
        prep.jitterOffset      = {f.jitterX, f.jitterY};
        prep.motionVectorScale = {f.motionScaleX, f.motionScaleY};
        prep.frameTimeDelta    = s.reset ? 16.67f : std::clamp(f.deltaMs, 1.f, 250.f);
        // FidelityFX expects distances at device Z=0 and Z=1 for reversed depth.
        prep.cameraNear              = f.invertedDepth ? camera.farPlane : camera.nearPlane;
        prep.cameraFar               = f.invertedDepth ? camera.nearPlane : camera.farPlane;
        prep.cameraFovAngleVertical  = camera.verticalFov;
        prep.viewSpaceToMetersFactor = camera.metersPerUnit;
        s.enabled = true; // Undo even a partially applied configuration on failure.
        if (!configure(s, true, log) ||
            !ok(s.api.Dispatch(&s.effect, &prep.header), "prepare", log)) {
            s.failed = true;
            return skip();
        }
        s.hudless          = false;
        s.acceptingHudless = true;
        return true;
    }

    bool set_hudless(ID3D12Resource *color, spdlog::logger &log) {
        auto &s = state();
        if (!s.acceptingHudless || !color)
            return false;
        const auto           desc = color->GetDesc();
        ComPtr<ID3D12Device> device;
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            desc.Width != s.desc.Width || desc.Height != s.desc.Height ||
            desc.Format != s.desc.Format || desc.DepthOrArraySize != 1 ||
            desc.SampleDesc.Count != 1 || (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
            FAILED(color->GetDevice(IID_PPV_ARGS(&device))) || device.Get() != s.device.Get())
            return false;

        // SDK 1.1.4 reads HUDLessColor at interpolation, not prepare. Keep the
        // same ID and callbacks so the provider doesn't reset its callback slot.
        s.acceptingHudless = false;
        if (!configure(s, true, log, color)) {
            // A failed Configure may already have replaced the provider's pointer.
            if (!configure(s, true, log)) {
                s.failed = true;
                disable_current(s, log);
            }
            return false;
        }
        s.hudless = true;
        return true;
    }

    uint64_t generated() {
        return state().generated;
    }

    bool disable(spdlog::logger &log) {
        auto &s = state();
        if (s.swap)
            ++s.id;
        return disable_current(s, log);
    }

    bool pause(spdlog::logger &log) {
        auto &s = state();
        if (!s.swap)
            return true;
        ffxDispatchDescFrameGenerationSwapChainWaitForPresentsDX12 wait {};
        wait.header.type =
            FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_WAIT_FOR_PRESENTS_DX12;
        if (!disable(log) || !ok(s.api.Dispatch(&s.swap, &wait.header), "wait for presents", log))
            return false;
        if (s.effect && !ok(s.api.DestroyContext(&s.effect, nullptr), "destroy effect", log))
            return false;
        s.effect         = nullptr;
        s.failed         = false;
        s.callbackResult = FFX_API_RETURN_OK;
        return true;
    }

    void shutdown(spdlog::logger &log) {
        auto &s = state();
        if (s.swap && pause(log) &&
            ok(s.api.DestroyContext(&s.swap, nullptr), "destroy swapchain", log))
            s = {};
    }
} // namespace fsr_fg
