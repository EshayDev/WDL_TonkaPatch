#include "rendering/temporal_params.hpp"

#include <cstring>

#include <array>
#include <memory>
#include <safetyhook.hpp>
#include <string_view>

namespace {
    using Result           = NVSDK_NGX_Result;
    using Params           = NVSDK_NGX_Parameter;
    constexpr auto success = NVSDK_NGX_Result_Success;
    constexpr auto missing = NVSDK_NGX_Result_FAIL_InvalidParameter;

    // Legion populates these values via its statically linked NGX parameter
    // helpers. For alternative upscalers the object is owned by the ASI, not
    // an NVIDIA driver. Text keys are literals in the pinned renderer module.
    struct Parameters final : Params {
        struct Entry {
            std::string_view key;
            uint64_t         bits {};
        };
        std::array<Entry, 64> values {};
        size_t                used {};

        template<class T>
        void put(const char *key, T value) {
            if (!key)
                return;
            size_t i = 0;
            while (i < used && values[i].key != key)
                ++i;
            if (i == values.size())
                return;
            if (i == used)
                ++used;
            values[i] = {key, 0};
            std::memcpy(&values[i].bits, &value, sizeof value);
        }
        template<class T>
        Result get(const char *key, T *value) const {
            if (!key || !value)
                return missing;
            for (size_t i = 0; i < used; ++i) {
                if (values[i].key == key) {
                    std::memcpy(value, &values[i].bits, sizeof *value);
                    return success;
                }
            }
            return missing;
        }
        // The SDK's overloads define the ABI used by the game's vtable calls.
#define PARAM_TYPE(T)                                      \
    void Set(const char *key, T value) override {          \
        put(key, value);                                   \
    }                                                      \
    Result Get(const char *key, T *value) const override { \
        return get(key, value);                            \
    }
        PARAM_TYPE(unsigned long long)
        PARAM_TYPE(float)
        PARAM_TYPE(double)
        PARAM_TYPE(unsigned)
        PARAM_TYPE(int)
        PARAM_TYPE(ID3D11Resource *)
        PARAM_TYPE(ID3D12Resource *)
        PARAM_TYPE(void *)
#undef PARAM_TYPE
        static Result dimensions(Params *p) {
            unsigned width {}, height {};
            p->Get(NVSDK_NGX_Parameter_Width, &width);
            p->Get(NVSDK_NGX_Parameter_Height, &height);
            if (!width || !height)
                return missing;
            // dlss::select_size applies the requested ratio to all three pairs
            // after the engine reads these results.
            for (auto key : {NVSDK_NGX_Parameter_OutWidth,
                             NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Width,
                             NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Width})
                p->Set(key, width);
            for (auto key : {NVSDK_NGX_Parameter_OutHeight,
                             NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Height,
                             NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Height})
                p->Set(key, height);
            p->Set(NVSDK_NGX_Parameter_Sharpness, 0.f);
            return success;
        }
        void Reset() override {
            used = 0;
            put(NVSDK_NGX_Parameter_SuperSampling_Available, 1);
            put(NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback, &dimensions);
        }
    };

    Parameters params;
    unsigned   token {};
    Result     initialize(void *, void *) {
        params.Reset();
        return success;
    }
    Result shutdown(void *) {
        return success;
    }
    Result parameters(void *, Params **out) {
        if (!out)
            return missing;
        *out = &params;
        return success;
    }
} // namespace

bool temporal_params::local(const NVSDK_NGX_Parameter *p) {
    return p == &params;
}
NVSDK_NGX_Handle *temporal_params::handle() {
    return reinterpret_cast<NVSDK_NGX_Handle *>(&token);
}

bool temporal_params::install(HMODULE engine, DWORD stamp) {
    auto *init = reinterpret_cast<BYTE *>(engine) + (stamp == 0x613a3c4f ? 0x75d6180 : 0x75d8a10);
    constexpr BYTE
               expected[] {0x56, 0x57, 0x48, 0x83, 0xec, 0x28, 0x48, 0x89, 0xce, 0x48, 0x8b, 0x05};
    const auto jumpsTo = [&](BYTE *site, const char *name) {
        int displacement {};
        std::memcpy(&displacement, site + 1, 4);
        return site[0] == 0xe9 &&
               reinterpret_cast<FARPROC>(site + 5 + displacement) == GetProcAddress(engine, name);
    };
    if (std::memcmp(init, expected, sizeof expected) ||
        !jumpsTo(init - 32, "NVSDK_NGX_D3D12_Shutdown") ||
        !jumpsTo(init - 13, "NVSDK_NGX_D3D12_GetParameters"))
        return false;
    struct Hooks {
        SafetyHookInline init, get, stop;
    };
    auto hooks  = std::make_unique<Hooks>();
    hooks->stop = safetyhook::create_inline(init - 32, shutdown);
    hooks->get  = safetyhook::create_inline(init - 16, parameters);
    if (!hooks->stop || !hooks->get)
        return false;
    hooks->init = safetyhook::create_inline(init, initialize);
    if (!hooks->init)
        return false;
    hooks.release();
    return true;
}
