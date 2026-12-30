#include <array>
#include <bit>
#include <mutex>
#include <wrl/client.h>
#include <xess/xess_d3d12.h>

#include "rendering/upscale.hpp"

namespace {
    struct Api {
        decltype(&xessD3D12CreateContext)    create {};
        decltype(&xessD3D12Init)             init {};
        decltype(&xessD3D12Execute)          execute {};
        decltype(&xessDestroyContext)        destroy {};
        decltype(&xessSetVelocityScale)      velocity {};
        decltype(&xessSetExposureMultiplier) exposure {};
    };

    Api load(spdlog::logger &log) {
        wchar_t    path[32768];
        const auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
        if (!length || length >= std::size(path))
            return {};
        const auto file = std::filesystem::path(path).parent_path() / L"libxess.dll";
        const auto dll =
            LoadLibraryExW(file.c_str(),
                           nullptr,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!dll) {
            log.warn("XeSS: could not load libxess.dll ({})", GetLastError());
            return {};
        }
        Api api {
            std::bit_cast<decltype(Api::create)>(GetProcAddress(dll, "xessD3D12CreateContext")),
            std::bit_cast<decltype(Api::init)>(GetProcAddress(dll, "xessD3D12Init")),
            std::bit_cast<decltype(Api::execute)>(GetProcAddress(dll, "xessD3D12Execute")),
            std::bit_cast<decltype(Api::destroy)>(GetProcAddress(dll, "xessDestroyContext")),
            std::bit_cast<decltype(Api::velocity)>(GetProcAddress(dll, "xessSetVelocityScale")),
            std::bit_cast<decltype(Api::exposure)>(
                GetProcAddress(dll, "xessSetExposureMultiplier"))};
        if (!api.create || !api.init || !api.execute || !api.destroy || !api.velocity ||
            !api.exposure) {
            log.warn("XeSS: missing SDK exports");
            FreeLibrary(dll);
            return {};
        }
        return api;
    }

    // Like FCP, select the preset from the requested mode, not the rounded render size.
    constexpr xess_quality_settings_t preset(const upscale::Frame &f) {
        using config::Quality;
        if (f.width == f.outputWidth && f.height == f.outputHeight)
            return XESS_QUALITY_SETTING_AA;
        switch (f.quality) {
            case Quality::Balanced:
                return XESS_QUALITY_SETTING_BALANCED;
            case Quality::Performance:
                return XESS_QUALITY_SETTING_PERFORMANCE;
            case Quality::UltraPerformance:
                return XESS_QUALITY_SETTING_ULTRA_PERFORMANCE;
            case Quality::UltraQuality:
                return XESS_QUALITY_SETTING_ULTRA_QUALITY;
            case Quality::UltraQualityPlus:
                return XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS;
            default:
                return XESS_QUALITY_SETTING_QUALITY;
        }
    }

    struct Key {
        ID3D12Device           *device;
        unsigned                width, height, flags;
        xess_quality_settings_t preset;
        bool                    operator==(const Key &) const = default;
    };

    struct Context {
        Key                   key {};
        xess_context_handle_t handle {};
        bool                  failed {};
    };
} // namespace

bool upscale::xess(const Frame &f, spdlog::logger &log) {
    if (!f.commands || !f.color || !f.motion || !f.output || (f.lowResMotion && !f.depth) ||
        !f.width || !f.height || f.width > f.outputWidth || f.height > f.outputHeight ||
        // Rounding to a multiple of four can lose two input pixels per axis.
        (f.width + 2) * 3 < f.outputWidth || (f.height + 2) * 3 < f.outputHeight)
        return false;
    static const Api api = load(log);
    if (!api.create)
        return false;
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(f.commands->GetDevice(IID_PPV_ARGS(&device))))
        return false;

    unsigned flags = XESS_INIT_FLAG_NONE;
    if (!f.lowResMotion)
        flags |= XESS_INIT_FLAG_HIGH_RES_MV;
    if (f.invertedDepth)
        flags |= XESS_INIT_FLAG_INVERTED_DEPTH;
    if (f.jitteredMotion)
        flags |= XESS_INIT_FLAG_JITTERED_MV;
    if (!f.hdr)
        flags |= XESS_INIT_FLAG_LDR_INPUT_COLOR;
    else
        flags |= f.exposure ? XESS_INIT_FLAG_EXPOSURE_SCALE_TEXTURE
                            : XESS_INIT_FLAG_ENABLE_AUTOEXPOSURE;

    // We only see the command list, not the queue fence. Never destroy contexts
    // with potentially outstanding GPU work. Bound the process-lifetime cache.
    static std::mutex             mutex;
    const std::lock_guard         lock(mutex);
    static std::array<Context, 8> contexts {};
    static Context               *previous {};
    const Key key {device.Get(), f.outputWidth, f.outputHeight, flags, preset(f)};
    auto     *last = previous;
    previous       = nullptr;
    Context *slot {};
    for (auto &entry : contexts) {
        if (!entry.key.device || entry.key == key) {
            slot = &entry;
            break;
        }
    }
    if (!slot) {
        static bool warned {};
        if (!warned) {
            log.warn("XeSS: context cache full. New configurations require a restart.");
            warned = true;
        }
        return false;
    }
    if (slot->failed)
        return false;
    const auto check = [&](xess_result_t result, const char *operation) {
        if (result >= XESS_RESULT_SUCCESS)
            return true;
        slot->failed = true;
        log.warn("XeSS: {} failed ({})", operation, static_cast<int>(result));
        return false;
    };
    if (!slot->handle) {
        slot->key = key;
        if (!check(api.create(device.Get(), &slot->handle), "context creation"))
            return false;
        xess_d3d12_init_params_t init {};
        init.outputResolution = {key.width, key.height};
        init.qualitySetting   = key.preset;
        init.initFlags        = flags;
        if (!check(api.init(slot->handle, &init), "initialization")) {
            api.destroy(slot->handle);
            slot->handle = nullptr;
            return false;
        }
        log.info("XeSS SR: {}x{} -> {}x{}, preset {}, flags {:#x}",
                 f.width,
                 f.height,
                 key.width,
                 key.height,
                 static_cast<int>(key.preset),
                 flags);
    }

    // FCP supplies pixel velocities and unscaled color. Legion also supplies
    // NGX motion-vector scales and pre-exposure, which may change per frame.
    const float multiplier = f.hdr && f.preExposure > 0 ? 1.f / f.preExposure : 1.f;
    if (!check(api.velocity(slot->handle, f.motionScaleX, f.motionScaleY), "velocity scale") ||
        !check(api.exposure(slot->handle, multiplier), "exposure multiplier"))
        return false;
    xess_d3d12_execute_params_t params {};
    params.pColorTexture         = f.color;
    params.pDepthTexture         = f.lowResMotion ? f.depth : nullptr;
    params.pVelocityTexture      = f.motion;
    params.pExposureScaleTexture = f.hdr ? f.exposure : nullptr;
    params.pOutputTexture        = f.output;
    params.inputWidth            = f.width;
    params.inputHeight           = f.height;
    params.jitterOffsetX         = f.jitterX;
    params.jitterOffsetY         = f.jitterY;
    params.exposureScale         = 1.f;
    params.resetHistory          = f.reset || last != slot;
    if (!check(api.execute(slot->handle, f.commands, &params), "execution"))
        return false;
    previous = slot;
    return true;
}
