#include "rendering/dlss.hpp"

#include <cstring>

#include <nvsdk_ngx_params.h>
#include <safetyhook.hpp>

namespace {
    using config::Quality;
    using config::Upscaler;
    struct Selection {
        unsigned ngx;
        float    scale;
    };
    Selection selected {};

    Selection selection(Upscaler method, Quality mode) {
        constexpr unsigned quality     = NVSDK_NGX_PerfQuality_Value_MaxQuality;
        constexpr unsigned balanced    = NVSDK_NGX_PerfQuality_Value_Balanced;
        constexpr unsigned performance = NVSDK_NGX_PerfQuality_Value_MaxPerf;
        constexpr unsigned ultra       = NVSDK_NGX_PerfQuality_Value_UltraPerformance;
        const bool         intel       = method == Upscaler::XeSS;
        switch (mode) {
            case Quality::Native:
                return {NVSDK_NGX_PerfQuality_Value_DLAA, 1.f};
            case Quality::Quality:
                return {quality, intel ? 1.f / 1.7f : 1.f / 1.5f};
            case Quality::Balanced:
                return {balanced, intel ? .5f : method == Upscaler::FSR ? 1.f / 1.7f : .58f};
            case Quality::Performance:
                return {performance, intel ? 1.f / 2.3f : .5f};
            case Quality::UltraPerformance:
                return {ultra, 1.f / 3.f};
            case Quality::UltraQuality:
                return {quality, 1.f / 1.5f};
            case Quality::UltraQualityPlus:
                return {quality, 1.f / 1.3f};
        }
        return {};
    }

    // R9D feeds both the NGX optimal-settings query and the saved quality used
    // at feature creation. Leave the game's profile and menu values untouched.
    void select_quality(SafetyHookContext &ctx) {
        ctx.r9 = selected.ngx;
    }

    // Replace the three dimension pairs only after a successful query, before
    // Legion calculates its jitter period and allocates the scene textures.
    void select_size(SafetyHookContext &ctx) {
        if (static_cast<unsigned>(ctx.rbp) != NVSDK_NGX_Result_Success)
            return;
        const auto *out = reinterpret_cast<const unsigned *>(ctx.r12);
        if (!out[0] || !out[1])
            return;
        // FCP's quality_render_size rounds scaled dimensions to four pixels.
        // Native AA must keep the exact output size, even for odd window sizes.
        const auto dimension = [](unsigned size) {
            return selected.scale == 1.f ? size
                                         : (static_cast<unsigned>(size * selected.scale + 2) & ~3u);
        };
        const auto width  = dimension(out[0]);
        const auto height = dimension(out[1]);
        if (!width || !height)
            return;
        for (unsigned offset : {0x28u, 0x30u, 0x38u}) {
            auto *pair = reinterpret_cast<unsigned *>(ctx.rsp + offset);
            pair[0]    = height;
            pair[1]    = width;
        }
    }

    // Legion's DX12 CreateFeature wrapper saves the feature in EBP and the
    // parameter block in RSI before checking the NGX dispatch pointer.
    void set_preset(SafetyHookContext &ctx) {
        if (static_cast<unsigned>(ctx.rbp) != NVSDK_NGX_Feature_SuperSampling || !ctx.rsi)
            return;
        auto              *params           = reinterpret_cast<NVSDK_NGX_Parameter *>(ctx.rsi);
        constexpr unsigned quality          = NVSDK_NGX_DLSS_Hint_Render_Preset_K;
        constexpr unsigned performance      = NVSDK_NGX_DLSS_Hint_Render_Preset_M;
        constexpr unsigned ultraPerformance = NVSDK_NGX_DLSS_Hint_Render_Preset_L;
        params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, quality);
        params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, quality);
        params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, quality);
        params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, performance);
        params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, ultraPerformance);
    }
} // namespace

bool dlss::install(HMODULE                 renderer,
                   DWORD                   stamp,
                   const config::Settings &settings,
                   spdlog::logger         &log) {
    auto *size = reinterpret_cast<BYTE *>(renderer) + (stamp == 0x613a3c4f ? 0x75dd3f4 : 0x75dfc84);
    auto *query = size - 0x18d;
    constexpr BYTE queryBytes[] {0x45, 0x89, 0xce, 0x49, 0x89, 0xd4, 0x48, 0x89, 0xce};
    constexpr BYTE sizeBytes[] {0x8b, 0x5c, 0x24, 0x3c, 0x8b, 0x44, 0x24, 0x30, 0x44,
                                0x8b, 0x44, 0x24, 0x34, 0x8b, 0x4c, 0x24, 0x28, 0x44,
                                0x8b, 0x7c, 0x24, 0x2c, 0x8b, 0x7c, 0x24, 0x38};
    if (std::memcmp(query, queryBytes, sizeof queryBytes) ||
        std::memcmp(size, sizeBytes, sizeof sizeBytes)) {
        log.warn("Unrecognized upscaling query. Keeping the game's settings.");
        return false;
    }
    auto *entry = GetProcAddress(renderer, "NVSDK_NGX_D3D12_CreateFeature");
    if (!entry)
        return false;
    auto *site = reinterpret_cast<BYTE *>(entry) + 0x41;
    constexpr BYTE
         expected[] {0x4c, 0x8b, 0xcf, 0x4c, 0x8b, 0xc6, 0x8b, 0xd5, 0x49, 0x8b, 0xce, 0xff, 0xd3};
    BYTE actual[sizeof expected];
    if (!ReadProcessMemory(GetCurrentProcess(), site, actual, sizeof actual, nullptr) ||
        std::memcmp(actual, expected, sizeof expected)) {
        log.warn("Unknown NGX CreateFeature dispatch. Keeping game presets.");
        return false;
    }
    selected = selection(settings.upscaler, settings.quality);
    struct Hooks {
        SafetyHookMid preset, size, query;
    };
    auto hooks    = std::make_unique<Hooks>();
    hooks->preset = safetyhook::create_mid(site, set_preset);
    hooks->size   = safetyhook::create_mid(size, select_size);
    hooks->query  = safetyhook::create_mid(query, select_quality);
    if (!hooks->preset || !hooks->size || !hooks->query) {
        log.warn("Could not attach upscaling mode hooks. Keeping game settings.");
        return false;
    }
    hooks.release();
    log.info("Upscaling: NGX quality {}, render scale {:.4f}", selected.ngx, selected.scale);
    return true;
}
