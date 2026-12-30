#include <algorithm>
#include <dx12/ffx_api_dx12.h>
#include <ffx_api_loader.h>
#include <ffx_upscale.h>
#include <filesystem>
#include <wrl/client.h>

#include "rendering/upscale.hpp"

namespace {
    ffxFunctions load_api(spdlog::logger &log) {
        std::wstring exe(32768, L'\0');
        const auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        if (!length || length >= exe.size())
            return {};
        exe.resize(length);
        const auto path =
            std::filesystem::path(exe).parent_path() / L"amd_fidelityfx_dx12.dll";
        const auto module =
            LoadLibraryExW(path.c_str(),
                           nullptr,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) {
            log.warn("FSR: could not load amd_fidelityfx_dx12.dll ({})", GetLastError());
            return {};
        }
        ffxFunctions api {};
        ffxLoadFunctions(&api, module);
        if (!api.CreateContext || !api.Dispatch || !api.DestroyContext) {
            log.warn("FSR: missing FidelityFX exports");
            FreeLibrary(module);
            return {};
        }
        return api;
    }

    unsigned context_flags(const upscale::Frame &frame) {
        unsigned flags = FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
        if (frame.hdr)
            flags |= FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE;
        if (frame.invertedDepth)
            flags |= FFX_UPSCALE_ENABLE_DEPTH_INVERTED;
        if (!frame.lowResMotion)
            flags |= FFX_UPSCALE_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS;
        if (frame.jitteredMotion)
            flags |= FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION;
        if (!frame.exposure)
            flags |= FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
        return flags;
    }

    struct Context {
        ID3D12Device *device {};
        unsigned      width {}, height {}, flags {};
        ffxContext    effect {};
    };
} // namespace

bool upscale::fsr(const Frame &frame, spdlog::logger &log) {
    if (!frame.commands || !frame.color || !frame.depth || !frame.motion || !frame.output ||
        !frame.width || !frame.height || frame.width > frame.outputWidth ||
        frame.height > frame.outputHeight)
        return false;

    static const auto api = load_api(log);
    if (!api.CreateContext)
        return false;
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(frame.commands->GetDevice(IID_PPV_ARGS(&device))))
        return false;

    // FCP transitions its own shared textures. Legion has already transitioned
    // depth and motion on the supplied list; describe their actual read state.
    const auto readState = frame.inputState == D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE
                               ? FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ
                               : FFX_API_RESOURCE_STATE_COMPUTE_READ;
    ffxDispatchDescUpscale d {};
    d.header.type   = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList   = frame.commands;
    d.color         = ffxApiGetResourceDX12(frame.color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.depth         = ffxApiGetResourceDX12(frame.depth, readState);
    d.motionVectors = ffxApiGetResourceDX12(frame.motion, readState);
    d.exposure      = ffxApiGetResourceDX12(frame.exposure, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.output        = ffxApiGetResourceDX12(frame.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    for (const auto *resource : {&d.color, &d.depth, &d.motionVectors, &d.exposure, &d.output}) {
        if (resource->resource && resource->description.format == FFX_API_SURFACE_FORMAT_UNKNOWN)
            return false;
    }
    if (!(d.output.description.usage & FFX_API_RESOURCE_USAGE_UAV))
        return false;

    // NGX exposes no completion fence here. Keep contexts alive rather than freeing
    // resources referenced by submitted lists. Bound the cache and fall back if full.
    static Context  contexts[2];
    static Context *previous {};
    const unsigned  flags   = context_flags(frame);
    Context        *current = nullptr;
    for (auto &ctx : contexts) {
        if (!ctx.effect) {
            ffxCreateBackendDX12Desc backend {};
            backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
            backend.device      = device.Get();
            ffxCreateContextDescUpscale desc {};
            desc.header        = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &backend.header};
            // Legion can vary the render subrect without recreating the feature.
            desc.maxRenderSize = desc.maxUpscaleSize = {frame.outputWidth, frame.outputHeight};
            desc.flags                               = flags;
            ffxContext effect {};
            const auto result = api.CreateContext(&effect, &desc.header, nullptr);
            if (result != FFX_API_RETURN_OK || !effect) {
                log.warn("FSR: context creation failed ({})", static_cast<unsigned>(result));
                return false;
            }
            ctx = {device.Get(), frame.outputWidth, frame.outputHeight, flags, effect};
            log.info("FSR: {}x{} -> {}x{}, flags {:#x}",
                     frame.width,
                     frame.height,
                     ctx.width,
                     ctx.height,
                     flags);
        }
        if (ctx.device == device.Get() && ctx.flags == flags && ctx.width == frame.outputWidth &&
            ctx.height == frame.outputHeight) {
            current = &ctx;
            break;
        }
    }
    if (!current) {
        log.warn("FSR: no free context for this output configuration");
        return false;
    }

    d.renderSize        = {frame.width, frame.height};
    d.upscaleSize       = {frame.outputWidth, frame.outputHeight};
    d.jitterOffset      = {frame.jitterX, frame.jitterY};
    d.motionVectorScale = {frame.motionScaleX, frame.motionScaleY};
    d.reset             = frame.reset || current != previous;
    d.frameTimeDelta    = d.reset || !(frame.deltaMs > 0.f)
                              ? 16.67f
                              : std::clamp(frame.deltaMs, 0.1f, 1000.f);
    d.preExposure       = frame.preExposure > 0.f ? frame.preExposure : 1.f;
    // As in FCP, reverse the distances for reversed Z.
    d.cameraNear              = frame.invertedDepth ? frame.farPlane : frame.nearPlane;
    d.cameraFar               = frame.invertedDepth ? frame.nearPlane : frame.farPlane;
    d.cameraFovAngleVertical  = frame.verticalFov;
    d.viewSpaceToMetersFactor = 1.f;
    const auto result         = api.Dispatch(&current->effect, &d.header);
    if (result != FFX_API_RETURN_OK) {
        previous = nullptr;
        log.warn("FSR: dispatch failed ({})", static_cast<unsigned>(result));
        return false;
    }
    previous = current;
    return true;
}
