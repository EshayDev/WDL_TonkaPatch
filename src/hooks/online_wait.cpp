#include "hooks/online_wait.hpp"

#include <cstring>

#include <atomic>
#include <safetyhook.hpp>

#include "game/addresses.hpp"

namespace {
    constexpr BYTE returnBytes[] {0x48, 0x8b, 0x4c, 0x24, 0x60, 0x48, 0x31, 0xe1, 0xe8};
    constexpr BYTE popBytes[] {0x90,
                               0x48,
                               0x83,
                               0xc4,
                               0x68,
                               0x5b,
                               0x5d,
                               0x5f,
                               0x5e,
                               0x41,
                               0x5c,
                               0x41,
                               0x5d,
                               0x41,
                               0x5e,
                               0x41,
                               0x5f,
                               0xc3};
    constexpr BYTE completionBytes[] {0x41,
                                      0x57,
                                      0x41,
                                      0x56,
                                      0x41,
                                      0x55,
                                      0x41,
                                      0x54,
                                      0x56,
                                      0x57,
                                      0x55,
                                      0x53,
                                      0x48,
                                      0x83,
                                      0xec,
                                      0x38,
                                      0x49,
                                      0x89,
                                      0xce};

    SafetyHookMid   *waitHook {};
    std::atomic_flag claimed {};
    std::atomic_bool observed {};
    void (*completeOffline)(void *) {};
    uintptr_t returnAddress {};

    template<size_t N>
    bool matches_wait_site(const BYTE *site, const BYTE (&expected)[N]) {
        BYTE actual[N];
        return ReadProcessMemory(GetCurrentProcess(), site, actual, N, nullptr) &&
               !std::memcmp(actual, expected, N);
    }

    void skip_wait(SafetyHookContext &ctx) {
        auto *screen = reinterpret_cast<BYTE *>(ctx.r14);
        if (!screen || *reinterpret_cast<DWORD *>(screen + 0x630) != 0x1b || claimed.test_and_set())
            return;
        // State 1B has released its temporary references but hasn't queued operation 8.
        // Mirror its failure flag and use operation F's connection-error continuation
        // (state 21, UI refresh and cleanup). No pending callbacks to race the menu.
        screen[0x822] = 1;
        completeOffline(screen);
        ctx.rip  = returnAddress;
        observed = true;
    }
} // namespace

bool online_wait::install(HMODULE engine, spdlog::logger &log) {
    auto *dispatch   = game::find(engine, game::online_dispatch);
    auto *transition = game::find(engine, game::offline_transition);
    if (!dispatch || !transition) {
        log.warn("Missing or ambiguous start screen signature. Keeping native online wait.");
        return false;
    }
    // The JNE immediately before dispatch skips to the shared epilogue.
    LONG distance;
    std::memcpy(&distance, dispatch - 4, sizeof distance);
    auto *resume = dispatch + distance;
    // State 21 is set at the same instruction within the offline handler on both APIs.
    auto *completion = transition - 0x2fa;
    if (!matches_wait_site(resume, returnBytes) || !matches_wait_site(resume + 13, popBytes) ||
        !matches_wait_site(completion, completionBytes)) {
        log.warn("Unrecognized start screen. Keeping native online wait.");
        return false;
    }
    completeOffline = reinterpret_cast<void (*)(void *)>(completion);
    returnAddress   = reinterpret_cast<uintptr_t>(resume);
    waitHook        = new SafetyHookMid(safetyhook::create_mid(dispatch, skip_wait));
    if (!*waitHook) {
        log.warn("Could not install online wait hook");
        return false;
    }
    log.info("Skip Online Wait armed for first start screen");
    return true;
}

bool online_wait::update(bool finish, spdlog::logger &log) {
    if (!observed && !finish)
        return true;
    claimed.test_and_set();
    log.info("Skip Online Wait: {}",
             observed.load() ? "offline continuation used" : "start screen not observed");
    if (!waitHook->disable())
        log.warn("Online wait hook remains in pass-through mode");
    return false;
}
