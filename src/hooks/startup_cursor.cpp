#include "hooks/startup_cursor.hpp"

#include <cstring>

#include <atomic>
#include <safetyhook.hpp>

namespace {
    // The native policy also changes during focus loss and window moves. Only
    // count a sustained request for a visible cursor from the game itself.
    constexpr ULONGLONG    stableRelease = 500;
    constexpr ULONGLONG    inactive      = ~0ULL;
    std::atomic<ULONGLONG> released {inactive};
    std::atomic_bool       prevented {};
    std::atomic<ULONGLONG> deadline {};
    std::atomic<ULONGLONG> firstRequestDeadline {};
    SafetyHookMid         *hook {};

    void policy(SafetyHookContext &ctx) {
        auto state = released.load();
        if (state == inactive)
            return;

        const auto now = GetTickCount64();
        if (now >= deadline || (!prevented && now >= firstRequestDeadline) ||
            (state && now - state >= stableRelease)) {
            released = inactive;
            return;
        }

        // At 1320, EDI combines window/focus blockers and CL is the native
        // visible-cursor request. Preserve both visible and blocked transitions.
        if (static_cast<unsigned>(ctx.rdi)) {
            if (state)
                released.compare_exchange_strong(state, 0);
            return;
        }
        if (ctx.rcx & 0xff) {
            if (prevented && !state)
                released.compare_exchange_strong(state, now);
            return;
        }
        if (state && !released.compare_exchange_strong(state, 0))
            return;

        // Let the original OR and branch choose the normal unclipped, visible
        // path. No saved position, ShowCursor loop or 64px capture to undo.
        ctx.rdi   = 1;
        prevented = true;
    }
} // namespace

bool startup_cursor::install(HMODULE engine, spdlog::logger &log) {
    auto          *base = reinterpret_cast<const BYTE *>(engine);
    constexpr BYTE decision[] {0x0f, 0xb6, 0xc1, 0x09, 0xf8, 0x88, 0x46, 0x05, 0x74, 0x66};
    constexpr BYTE release[] {0xc6, 0x46, 0x06, 0x00, 0x31, 0xc9, 0xff, 0x15};
    constexpr BYTE capture[] {0x66, 0xc7, 0x46, 0x06, 0x01, 0x01};
    const auto     matches = [base]<size_t N>(size_t offset, const BYTE(&expected)[N]) {
        BYTE bytes[N];
        return ReadProcessMemory(GetCurrentProcess(), base + offset, bytes, N, nullptr) &&
               std::memcmp(bytes, expected, N) == 0;
    };
    if (!matches(0x1320, decision) || !matches(0x134c, release) || !matches(0x13b8, capture)) {
        log.warn("Cursor policy does not match. Keeping native capture.");
        return false;
    }
    // Keep trampoline storage valid until process exit, even for a callback
    // already in flight when the worker disables the hook.
    hook = new SafetyHookMid(
        safetyhook::create_mid(reinterpret_cast<uintptr_t>(engine) + 0x1320, policy));
    if (!*hook) {
        log.warn("Could not install startup cursor hook");
        return false;
    }
    log.info("Startup cursor: waiting for splash");
    return true;
}

bool startup_cursor::update(ULONGLONG start, bool splash, spdlog::logger &log) {
    static bool armed = false;
    const auto  now   = GetTickCount64();
    if (!armed && splash) {
        armed                = true;
        deadline             = start + 90000;
        firstRequestDeadline = deadline.load();
        released             = 0;
    }
    if (armed && !splash && firstRequestDeadline == deadline.load())
        firstRequestDeadline = now + 2000;

    auto state = released.load();
    if (armed && state != inactive && state && now >= state + stableRelease)
        released.compare_exchange_strong(state, inactive);
    if (now < start + 90000 &&
        (!armed || (released != inactive && (prevented || now < firstRequestDeadline))))
        return true;
    released = inactive;
    if (!hook->disable())
        log.warn("Cursor hook remains installed in pass-through mode");
    return false;
}
