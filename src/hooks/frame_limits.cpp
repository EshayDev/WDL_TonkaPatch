#include "hooks/frame_limits.hpp"

#include <safetyhook.hpp>

#include "game/addresses.hpp"

namespace {
    SafetyHookMid *limitHook {}, *renderHook {};
    uintptr_t      yieldAddress {};

    void clear_forced_limit(SafetyHookContext &ctx) {
        // The next CMP selects EAX only for the forced 30 FPS mode. Zero
        // disables the frame timer. Other paths load their own setting.
        if (reinterpret_cast<const BYTE *>(ctx.rsi)[0x23c])
            ctx.rax = 0;
    }

    void skip_render_wait(SafetyHookContext &ctx) {
        // Take the elapsed-time exit, retaining the yield and timestamp update.
        ctx.rip = yieldAddress;
    }
} // namespace

void frame_limits::install(HMODULE engine, spdlog::logger &log) {
    auto *selector = game::find(engine, game::frame_selector);
    auto *compare  = game::find(engine, game::frame_elapsed);
    auto *target   = game::find(engine, game::frame_yield);

    // UCOMISS must reference 1/30 s and its JAE must reach the yield/timestamp path.
    LONG  constant, distance;
    DWORD interval;
    if (!selector || !compare || !target ||
        !ReadProcessMemory(GetCurrentProcess(), compare + 3, &constant, 4, nullptr) ||
        !ReadProcessMemory(GetCurrentProcess(), compare + 9, &distance, 4, nullptr) ||
        compare + 13 + distance != target ||
        !ReadProcessMemory(GetCurrentProcess(), compare + 7 + constant, &interval, 4, nullptr) ||
        interval != 0x3d088889) {
        log.warn("Unrecognized frame limiter. Keeping native limits.");
        return;
    }
    yieldAddress = reinterpret_cast<uintptr_t>(target);
    limitHook    = new SafetyHookMid(safetyhook::create_mid(selector, clear_forced_limit));
    renderHook   = new SafetyHookMid(safetyhook::create_mid(compare, skip_render_wait));
    log.info("30 FPS overrides: frame timer={}, renderer={}", bool(*limitHook), bool(*renderHook));
}
