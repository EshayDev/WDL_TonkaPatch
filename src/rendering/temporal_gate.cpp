#include "rendering/temporal_gate.hpp"

#include <cstring>

#include <memory>
#include <safetyhook.hpp>

#include "game/addresses.hpp"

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

    BYTE *relative_target(BYTE *next) {
        int displacement {};
        std::memcpy(&displacement, next - sizeof displacement, sizeof displacement);
        return next + displacement;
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

    bool install_quality_controls(HMODULE renderer) {
        auto *refresh = game::find(renderer, game::temporal_refresh);
        auto *apply   = game::find(renderer, game::temporal_apply);
        auto *change  = game::find(renderer, game::temporal_change);
        auto *scale   = game::find(renderer, game::temporal_scale);
        if (!refresh || !apply || !change || !scale || refresh + 0x55 != apply ||
            change + 0x119 != scale)
            return false;

        applyAaSelection     = reinterpret_cast<uintptr_t>(apply);
        checkResolutionScale = reinterpret_cast<uintptr_t>(scale);
        struct Controls {
            SafetyHookMid refresh, change;
        };
        auto controls     = std::make_unique<Controls>();
        controls->refresh = safetyhook::create_mid(refresh, keep_aa_selection);
        controls->change  = safetyhook::create_mid(change, keep_effects);
        if (!controls->refresh || !controls->change)
            return false;
        controls.release();
        return true;
    }
} // namespace

bool temporal_gate::install(HMODULE renderer, spdlog::logger &log, bool replaceNgx) {
    auto *vendor    = replaceNgx ? game::find(renderer, game::temporal_vendor) : nullptr;
    auto *scene     = game::find(renderer, game::temporal_scene);
    auto *construct = game::find(renderer, game::temporal_constructor);
    auto *mode      = game::find(renderer, game::temporal_mode);
    auto *query     = game::find(renderer, game::temporal_manager);
    auto *available = game::find(renderer, game::temporal_available);

    // Both adjacent accessors load the same manager. The first tail-calls
    // the size query, whose prologue ends at the availability check.
    auto                    *slot = query ? relative_target(query + 7) : nullptr;
    MEMORY_BASIC_INFORMATION region {};
    if (!slot || !available || !scene || !construct || !mode ||
        relative_target(scene + 19) != construct || relative_target(query + 12) != available - 29 ||
        relative_target(query + 23) != slot ||
        (replaceNgx && (!vendor || relative_target(vendor + 27) != slot)) ||
        !VirtualQuery(slot, &region, sizeof region) || region.AllocationBase != renderer ||
        region.State != MEM_COMMIT || (region.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        reinterpret_cast<uintptr_t>(slot) % alignof(void *)) {
        log.warn("Unrecognized temporal renderer. Keeping native availability and AA mode.");
        return false;
    }

    manager = reinterpret_cast<const BYTE *const *>(slot);
    if (replaceNgx)
        createManager = reinterpret_cast<uintptr_t>(vendor + 6);
    struct Hooks {
        SafetyHookMid scene, mode, vendor;
    };
    auto hooks   = std::make_unique<Hooks>();
    hooks->scene = safetyhook::create_mid(scene, prepare_scene);
    hooks->mode  = safetyhook::create_mid(mode, select_temporal);
    if (hooks->scene && hooks->mode && replaceNgx)
        hooks->vendor = safetyhook::create_mid(vendor, allow_replacement);
    if (!hooks->scene || !hooks->mode || (replaceNgx && !hooks->vendor)) {
        log.warn("Could not attach temporal renderer hooks. Keeping native settings.");
        return false;
    }
    hooks.release();
    // The graphics menu moved independently of the DX12 renderer.
    if (install_quality_controls(renderer))
        log.info("Temporal AA: independent reflection and AO controls installed");
    else
        log.warn("Unknown graphics menu. Keeping native reflection and AO restrictions.");
    log.info("Temporal renderer: {}. Mode requires successful initialization.",
             replaceNgx ? "replacement" : "native NGX");
    return true;
}
