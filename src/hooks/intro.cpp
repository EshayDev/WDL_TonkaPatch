#include "hooks/intro.hpp"

#include <atomic>
#include <safetyhook.hpp>

#include "game/addresses.hpp"

namespace {
    SafetyHookMid    *introHook {};
    std::atomic<bool> applied {};

    void skip_intro(SafetyHookContext &ctx) {
        // The global command line may already have been parsed. Apply the
        // same byte as -noIntroVideo at the join, before the rumble check.
        reinterpret_cast<BYTE *>(ctx.rsi)[0xb9] = 0;
        applied                                 = true;
    }
} // namespace

bool intro::install(HMODULE engine, spdlog::logger &log) {
    auto *site = game::find(engine, game::intro_options);
    // The two 16-byte sequences must reference adjacent command-line flags.
    LONG introFlag, rumbleFlag;
    if (!site || !ReadProcessMemory(GetCurrentProcess(), site + 2, &introFlag, 4, nullptr) ||
        !ReadProcessMemory(GetCurrentProcess(), site + 18, &rumbleFlag, 4, nullptr) ||
        static_cast<LONGLONG>(introFlag) - rumbleFlag != 15) {
        log.warn("Intro option not recognized. Keeping native startup videos.");
        return false;
    }
    introHook = new SafetyHookMid(safetyhook::create_mid(site + 16, skip_intro));
    if (!*introHook) {
        log.warn("Could not install intro skip");
        return false;
    }
    log.info("Intro skip: waiting for startup options");
    return true;
}

bool intro::update(bool finish, spdlog::logger &log) {
    if (!applied && !finish)
        return true;
    if (applied)
        log.info("Intro skip: native -noIntroVideo option enabled");
    else
        log.warn("Intro skip: startup option was not observed");
    if (!introHook->disable())
        log.warn("Could not detach intro option hook");
    return false;
}
