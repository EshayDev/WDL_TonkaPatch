#include "hooks/online_wait.hpp"

#include <cstring>

#include <atomic>
#include <safetyhook.hpp>

namespace {
    constexpr BYTE dispatchBytes[] {
        0x48, 0x8b, 0x0d, 0x15, 0x2b, 0x5f, 0x05, 0xe8, 0xb8, 0xf0, 0xb6, 0x01, 0x80, 0x78, 0x29, 0};
    constexpr BYTE returnBytes[] {0x48, 0x8b, 0x4c, 0x24, 0x60, 0x48, 0x31, 0xe1, 0xe8, 0xba, 0x8e,
                                  0x6d, 0x03, 0x90, 0x48, 0x83, 0xc4, 0x68, 0x5b, 0x5d, 0x5f, 0x5e,
                                  0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0xc3};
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
    constexpr BYTE transitionBytes[] {0x41,
                                      0xc7,
                                      0x86,
                                      0x30,
                                      0x06,
                                      0,
                                      0,
                                      0x21,
                                      0,
                                      0,
                                      0,
                                      0x4c,
                                      0x89,
                                      0xf1,
                                      0xe8,
                                      0xe3,
                                      0xcc,
                                      0xff,
                                      0xff};
    SafetyHookMid *waitHook {};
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
    auto *base = reinterpret_cast<BYTE *>(engine);
    if (!matches_wait_site(base + 0x5d2155c, dispatchBytes) ||
        !matches_wait_site(base + 0x5d21699, returnBytes) ||
        !matches_wait_site(base + 0x5d24fb0, completionBytes) ||
        !matches_wait_site(base + 0x5d252aa, transitionBytes)) {
        log.warn("Unrecognized start screen. Keeping native online wait.");
        return false;
    }
    completeOffline = reinterpret_cast<void (*)(void *)>(base + 0x5d24fb0);
    returnAddress   = reinterpret_cast<uintptr_t>(base + 0x5d21699);
    waitHook        = new SafetyHookMid(safetyhook::create_mid(base + 0x5d2155c, skip_wait));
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
    if (!waitHook->disable())
        log.warn("Online wait hook remains in pass-through mode");
    return false;
}
