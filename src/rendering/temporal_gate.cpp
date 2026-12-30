#include "rendering/temporal_gate.hpp"

#include <cstring>

#include <memory>
#include <safetyhook.hpp>

namespace {
    uintptr_t          createManager {};
    uintptr_t          applyAaSelection {}, checkResolutionScale {};
    const BYTE *const *manager {};

    void allow_replacement(SafetyHookContext &ctx) {
        // Skip just the NVIDIA adapter test, after the game-mode check.
        ctx.rip = createManager;
    }

    bool temporal_available() {
        // Manager +10 starts clear and is set only after Init and
        // SuperSampling.Available succeed.
        const auto *ngx = *manager;
        return ngx && ngx[0x10];
    }

    void select_mode(uintptr_t settings) {
        if (!settings || !temporal_available())
            return;

        auto &mode = *reinterpret_cast<DWORD *>(settings + 0x348);
        if (mode != 7)
            mode = 7;
    }

    void prepare_scene(SafetyHookContext &ctx) {
        // The renderer has checked game mode and adapter +23 (NGX available).
        // [R13+10] is the settings object passed to the temporal pass constructor.
        // Select AA before any views are prepared, not just at the size query.
        select_mode(*reinterpret_cast<const uintptr_t *>(ctx.r13 + 0x10));
    }

    void select_temporal(SafetyHookContext &ctx) {
        // Reapply after settings changes. Keep the engine's pass and per-view
        // checks, including the exclusion of views without temporal inputs.
        if (ctx.rcx)
            select_mode(ctx.rbp);
    }

    template<size_t N>
    bool matches(const BYTE *site, const BYTE (&expected)[N]) {
        BYTE actual[N];
        return ReadProcessMemory(GetCurrentProcess(), site, actual, N, nullptr) &&
               !std::memcmp(actual, expected, N);
    }

    // The menu enforces the dependency in both directions. The renderer has
    // its own temporal path, so leave the player's actual AA and quality
    // selections alone. Do not bypass DLSS or resolution-scale constraints.
    void keep_aa_selection(SafetyHookContext &ctx) {
        if (!temporal_available())
            return;
        // EDI already holds the selected AA index. BL is the widget enable bit.
        ctx.rbx = (ctx.rbx & ~uintptr_t {0xff}) | 0x40;
        ctx.rip = applyAaSelection;
    }

    void keep_effects(SafetyHookContext &ctx) {
        if (!temporal_available())
            return;
        // Non-TAA selection: skip the AO reset and reflection downgrade only.
        ctx.rip = checkResolutionScale;
    }

    bool install_quality_controls(BYTE *menu) {
        constexpr BYTE reflectionCheck[] {0x48, 0x8b, 0x86, 0x68, 7,    0,    0,    0x48, 0x85,
                                          0xc0, 0x74, 0x0f, 0xf6, 0x40, 0x70, 0x40, 0x74, 9,
                                          0x83, 0xb8, 0xe4, 0,    0,    0,    1,    0x77, 0x33};
        constexpr BYTE apply[] {0x48,
                                0x8b,
                                0x8e,
                                0x90,
                                7,
                                0,
                                0,
                                0x89,
                                0xfa,
                                0x45,
                                0x31,
                                0xc0,
                                0x41,
                                0xb9,
                                3,
                                0,
                                0,
                                0};
        constexpr BYTE aaCheck[] {0x83, 0xb8, 0xe4, 0,    0,    0,    3,    0x0f, 0x84, 0x86,
                                  1,    0,    0,    0x48, 0x89, 0xce, 0x48, 0x8b, 0x89, 0x88,
                                  7,    0,    0,    0x48, 0x85, 0xc9, 0x74, 0x50};
        constexpr BYTE scale[] {0x48,
                                0x8b,
                                0x86,
                                0xa0,
                                7,
                                0,
                                0,
                                0x48,
                                0x85,
                                0xc0,
                                0x74,
                                0x5e,
                                0xf6,
                                0x40,
                                0x70,
                                0x40};
        if (!matches(menu + 0x5d6bf60, reflectionCheck) || !matches(menu + 0x5d6bfb5, apply) ||
            !matches(menu + 0x5d6da16, aaCheck) || !matches(menu + 0x5d6db3f, scale))
            return false;

        applyAaSelection     = reinterpret_cast<uintptr_t>(menu + 0x5d6bfb5);
        checkResolutionScale = reinterpret_cast<uintptr_t>(menu + 0x5d6db3f);
        struct Controls {
            SafetyHookMid refresh, change;
        };
        auto controls     = std::make_unique<Controls>();
        controls->refresh = safetyhook::create_mid(menu + 0x5d6bf60, keep_aa_selection);
        controls->change  = safetyhook::create_mid(menu + 0x5d6da26, keep_effects);
        if (!controls->refresh || !controls->change)
            return false;
        controls.release();
        return true;
    }
} // namespace

bool temporal_gate::install(HMODULE renderer, DWORD stamp, spdlog::logger &log, bool replaceNgx) {
    if (!renderer ||
        (stamp != 0x613a3c4f && stamp != 0x65393dac && stamp != 0x65393a4f && stamp != 0x65393bc8))
        return false;

    auto          *base = reinterpret_cast<BYTE *>(renderer);
    auto          *code = base + (stamp == 0x613a3c4f ? 0 : 0x2890);
    constexpr BYTE vendor[] {0x80,
                             0xbc,
                             0x24,
                             0xa7,
                             0,
                             0,
                             0,
                             0,
                             0x74,
                             0x20,
                             0x80,
                             0x78,
                             0x21,
                             0,
                             0x74,
                             0x1a,
                             0x8b,
                             0x05};
    constexpr BYTE scene[] {0x4d, 0x8b, 0x85, 0xd8, 0x0a, 0,    0,    0x49, 0x8b,
                            0x55, 0x10, 0x48, 0x89, 0xc1, 0xe8, 0x22, 0x71, 0x2f,
                            0,    0x49, 0x89, 0xb5, 0x88, 0x0b, 0,    0};
    constexpr BYTE mode[] {0x49, 0x8b, 0x8c, 0x24, 0x88, 0x0b, 0,    0,    0x48, 0x85, 0xc9,
                           0x0f, 0x84, 0xa3, 1,    0,    0,    0x41, 0x80, 0x7e, 0x63, 0,
                           0x0f, 0x84, 0x98, 1,    0,    0,    0x83, 0xbd, 0x48, 3,    0,
                           0,    7,    0x0f, 0x85, 0x8b, 1,    0,    0};
    constexpr BYTE query[] {0x48, 0x8b, 0x0d};
    constexpr BYTE available[] {0x80, 0x79, 0x10, 0, 0x0f, 0x84, 0xa3, 2, 0, 0};
    DWORD          displacement {};
    if ((replaceNgx && !matches(code + 0x7213758, vendor)) || !matches(code + 0x72f0baf, mode) ||
        !matches(code + 0x72e93bb, scene) || !matches(code + 0x75e0730, query) ||
        !matches(code + 0x75dd25d, available) ||
        !ReadProcessMemory(GetCurrentProcess(), code + 0x75e0733, &displacement, 4, nullptr) ||
        displacement != (stamp == 0x613a3c4f ? 0x4045161u : 0x404a9d1u)) {
        log.warn("Unrecognized temporal renderer. Keeping native availability and AA mode.");
        return false;
    }

    manager       = reinterpret_cast<const BYTE *const *>(code + 0x75e0737 + displacement);
    createManager = reinterpret_cast<uintptr_t>(code + 0x7213768);
    struct Hooks {
        SafetyHookMid scene, mode, vendor;
    };
    auto hooks   = std::make_unique<Hooks>();
    hooks->scene = safetyhook::create_mid(code + 0x72e93bb, prepare_scene);
    hooks->mode  = safetyhook::create_mid(code + 0x72f0bcb, select_temporal);
    if (hooks->scene && hooks->mode && replaceNgx)
        hooks->vendor = safetyhook::create_mid(code + 0x7213762, allow_replacement);
    if (!hooks->scene || !hooks->mode || (replaceNgx && !hooks->vendor)) {
        log.warn("Could not attach temporal renderer hooks. Keeping native settings.");
        return false;
    }
    hooks.release();
    // The graphics menu moved independently of the DX12 renderer.
    if (install_quality_controls(base + (stamp == 0x613a3c4f ? 0 : 0x1550)))
        log.info("Temporal AA: independent reflection and AO controls installed");
    else
        log.warn("Unknown graphics menu. Keeping native reflection and AO restrictions.");
    log.info("Temporal renderer: {}. Mode requires successful initialization.",
             replaceNgx ? "replacement" : "native NGX");
    return true;
}
