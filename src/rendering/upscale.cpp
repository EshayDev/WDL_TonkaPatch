#include "rendering/upscale.hpp"

#include <cstring>

#include <chrono>
#include <mutex>
#include <nvsdk_ngx_params.h>
#include <safetyhook.hpp>
#include <utility>

#include "rendering/frames.hpp"
#include "rendering/temporal_params.hpp"

namespace {
    using Params = NVSDK_NGX_Parameter;
    using Handle = NVSDK_NGX_Handle;
    using Result = NVSDK_NGX_Result;
    using Method = config::Upscaler;
    using Clock  = std::chrono::steady_clock;
    using List   = ID3D12GraphicsCommandList;

    struct Bridge {
        SafetyHookInline                create, evaluate, release;
        std::shared_ptr<spdlog::logger> log;
        std::mutex                      lock;
        Method                          method {};
        config::Quality                 quality {};
        Handle                         *handle {};
        upscale::Frame                  base {};
        Clock::time_point               last {};
        bool                            first {}, failed {};
    };
    Bridge *bridge {};

    template<class T>
    T read(const Params *params, const char *key, T fallback = {}) {
        T value {};
        return params->Get(key, &value) == NVSDK_NGX_Result_Success ? value : fallback;
    }

    // A local handle never crosses the NVIDIA API boundary.
    Result create(List *list, unsigned feature, Params *params, Handle **out) {
        auto &b        = *bridge;
        auto  original = b.create.original<decltype(&create)>();
        if (feature != NVSDK_NGX_Feature_SuperSampling || !params)
            return original(list, feature, params, out);
        const auto     flags = read<int>(params, NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags, -1);
        upscale::Frame f {};
        f.quality        = b.quality;
        f.width          = read<unsigned>(params, NVSDK_NGX_Parameter_Width);
        f.height         = read<unsigned>(params, NVSDK_NGX_Parameter_Height);
        f.outputWidth    = read<unsigned>(params, NVSDK_NGX_Parameter_OutWidth);
        f.outputHeight   = read<unsigned>(params, NVSDK_NGX_Parameter_OutHeight);
        f.hdr            = flags & NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
        f.invertedDepth  = flags & NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
        f.lowResMotion   = flags & NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
        f.jitteredMotion = flags & NVSDK_NGX_DLSS_Feature_Flags_MVJittered;
        const bool local = temporal_params::local(params);
        if (local && !out)
            return NVSDK_NGX_Result_FAIL_InvalidParameter;
        if (local)
            *out = temporal_params::handle();
        auto result = local ? NVSDK_NGX_Result_Success : original(list, feature, params, out);
        std::lock_guard guard(b.lock);
        if (result != NVSDK_NGX_Result_Success)
            b.log->warn("NGX feature creation failed ({:#x})", unsigned(result));
        if (result == NVSDK_NGX_Result_Success && out && *out) {
            b.handle = *out;
            b.base   = f;
            b.first  = true;
            b.failed = flags < 0;
            b.last   = {};
        }
        return result;
    }

    Result release(Handle *handle) {
        auto &b = *bridge;
        {
            std::lock_guard guard(b.lock);
            if (handle == b.handle)
                b.handle = nullptr;
        }
        return handle == temporal_params::handle()
                   ? NVSDK_NGX_Result_Success
                   : b.release.original<decltype(&release)>()(handle);
    }

    bool fits(ID3D12Resource *texture, unsigned width, unsigned height) {
        if (!texture || !width || !height)
            return false;
        const auto desc = texture->GetDesc();
        return desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Width >= width &&
               desc.Height >= height && desc.SampleDesc.Count == 1;
    }

    bool dispatch(Bridge &b, List *list, Params *params) {
        auto f     = b.base;
        f.commands = list;
        // Legion's temporal adapter requests 0xc0 for depth and motion, then
        // flushes its barriers before invoking EvaluateFeature.
        f.inputState = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
        f.color      = read<ID3D12Resource *>(params, NVSDK_NGX_Parameter_Color);
        f.depth      = read<ID3D12Resource *>(params, NVSDK_NGX_Parameter_Depth);
        f.motion     = read<ID3D12Resource *>(params, NVSDK_NGX_Parameter_MotionVectors);
        f.output     = read<ID3D12Resource *>(params, NVSDK_NGX_Parameter_Output);
        f.exposure   = read<ID3D12Resource *>(params, NVSDK_NGX_Parameter_ExposureTexture);
        const auto width =
            read<unsigned>(params, NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width);
        const auto height =
            read<unsigned>(params, NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height);
        if (width && height) {
            f.width  = width;
            f.height = height;
        }
        f.motionScaleX = read(params, NVSDK_NGX_Parameter_MV_Scale_X, 1.f);
        f.motionScaleY = read(params, NVSDK_NGX_Parameter_MV_Scale_Y, 1.f);
        f.jitterX      = read<float>(params, NVSDK_NGX_Parameter_Jitter_Offset_X);
        f.jitterY      = read<float>(params, NVSDK_NGX_Parameter_Jitter_Offset_Y);
        f.preExposure  = read(params, NVSDK_NGX_Parameter_DLSS_Pre_Exposure, 1.f);
        f.reset        = b.first || read<int>(params, NVSDK_NGX_Parameter_Reset) != 0;
        const auto now = Clock::now();
        f.deltaMs      = b.first ? 16.67f
                                 : std::chrono::duration<float, std::milli>(now - b.last).count();
        b.last         = now;
        if (!b.failed && fits(f.depth, f.width, f.height) && fits(f.motion, f.width, f.height) &&
            fits(f.output, f.outputWidth, f.outputHeight))
            frames::resolve(f);
        if (b.method == Method::DLSS || b.failed || !fits(f.color, f.width, f.height) ||
            !fits(f.depth, f.width, f.height) || !fits(f.output, f.outputWidth, f.outputHeight) ||
            !fits(f.motion,
                  f.lowResMotion ? f.width : f.outputWidth,
                  f.lowResMotion ? f.height : f.outputHeight) ||
            !(f.output->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
            return false;
        const auto run = [&](Method method) {
            return method == Method::FSR ? upscale::fsr(f, *b.log) : upscale::xess(f, *b.log);
        };
        if (run(b.method))
            return true;
        if (!temporal_params::local(params))
            return false;
        f.reset          = true;
        const auto other = b.method == Method::FSR ? Method::XeSS : Method::FSR;
        if (!run(other))
            return false;
        b.method = other;
        b.log->warn("Switched temporal backend to {}", other == Method::FSR ? "FSR" : "XeSS");
        return true;
    }

    Result evaluate(List *list, Handle *handle, Params *params, void *callback) {
        auto            &b        = *bridge;
        auto             original = b.evaluate.original<decltype(&evaluate)>();
        std::unique_lock guard(b.lock);
        if (!handle || handle != b.handle || !list || !params ||
            (!b.first && (b.failed || (b.method == Method::DLSS && !frames::collecting())))) {
            if (handle == temporal_params::handle() || temporal_params::local(params))
                return NVSDK_NGX_Result_Fail;
            guard.unlock();
            return original(list, handle, params, callback);
        }
        bool replaced = false;
        try {
            replaced = dispatch(b, list, params);
        } catch (const std::exception &e) {
            b.log->warn("Temporal resolve failed: {}", e.what());
        }
        const bool first = std::exchange(b.first, false);
        if (replaced)
            return NVSDK_NGX_Result_Success;
        if (handle == temporal_params::handle() || temporal_params::local(params)) {
            b.failed = true;
            b.log->error("No usable temporal backend. Returning renderer failure.");
            return NVSDK_NGX_Result_Fail;
        }
        const bool reset = b.method != Method::DLSS && !first;
        if (b.method != Method::DLSS) {
            b.failed = true;
            b.log->warn("Using DLSS until the next feature creation");
        }
        guard.unlock();
        // DLSS history is stale after any successful replacement.
        const int previous = reset ? read<int>(params, NVSDK_NGX_Parameter_Reset) : 0;
        if (reset)
            params->Set(NVSDK_NGX_Parameter_Reset, 1);
        const auto result = original(list, handle, params, callback);
        if (reset)
            params->Set(NVSDK_NGX_Parameter_Reset, previous);
        if ((first || reset) && result != NVSDK_NGX_Result_Success)
            b.log->warn("NGX evaluation failed ({:#x})", unsigned(result));
        return result;
    }
} // namespace

bool upscale::install(HMODULE          engine,
                      config::Upscaler method,
                      config::Quality  quality,
                      spdlog::logger  &log) {
    if (bridge)
        return false;
    auto *c = reinterpret_cast<BYTE *>(GetProcAddress(engine, "NVSDK_NGX_D3D12_CreateFeature"));
    auto *e = reinterpret_cast<BYTE *>(GetProcAddress(engine, "NVSDK_NGX_D3D12_EvaluateFeature"));
    auto *r = reinterpret_cast<BYTE *>(GetProcAddress(engine, "NVSDK_NGX_D3D12_ReleaseFeature"));
    constexpr BYTE prologue[] {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10};
    constexpr BYTE releaseBytes[] {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20};
    if (!c || !e || !r || e != c + 0xc0 || r != c + 0x70 ||
        std::memcmp(c, prologue, sizeof prologue) || std::memcmp(e, prologue, sizeof prologue) ||
        std::memcmp(r, releaseBytes, sizeof releaseBytes)) {
        log.warn("Unrecognized NGX wrappers. Keeping native DLSS.");
        return false;
    }
    bridge     = new Bridge;
    auto &b    = *bridge;
    b.log      = log.clone("upscaling");
    b.method   = method;
    b.quality  = quality;
    b.create   = safetyhook::create_inline(c, create, SafetyHookInline::StartDisabled);
    b.evaluate = safetyhook::create_inline(e, evaluate, SafetyHookInline::StartDisabled);
    b.release  = safetyhook::create_inline(r, release, SafetyHookInline::StartDisabled);
    if (!b.create || !b.evaluate || !b.release || !b.release.enable() || !b.evaluate.enable() ||
        !b.create.enable()) {
        log.warn("Could not attach NGX bridge. Keeping native DLSS.");
        return false;
    }
    log.info("NGX bridge attached: {}",
             method == Method::FSR    ? "FSR"
             : method == Method::XeSS ? "XeSS"
                                      : "DLSS");
    return true;
}
