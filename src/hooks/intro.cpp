#include "hooks/intro.hpp"

#include <cstring>

#include <atomic>
#include <safetyhook.hpp>

namespace {
    SafetyHookMid    *introHook {};
    std::atomic<bool> applied {};

    void skip_intro(SafetyHookContext &ctx) {
        // The global command line may already have been parsed. Apply the
        // same byte as -noIntroVideo at the join, before the rumble check.
        reinterpret_cast<BYTE *>(ctx.rsi)[0xb9] = 0;
        applied                                 = true;
    }

    bool matches_option(const BYTE *site) {
        // Two adjacent CMP/JE/store sequences consume the intro and rumble
        // flags. The flags are adjacent bytes even though the RVAs vary.
        BYTE code[32];
        if (!ReadProcessMemory(GetCurrentProcess(), site, code, sizeof code, nullptr))
            return false;
        const auto check = [&](size_t offset, BYTE field) {
            const BYTE store[] {0, 0x74, 7, 0xc6, 0x86, field, 0, 0, 0, 0};
            return code[offset] == 0x80 && code[offset + 1] == 0x3d &&
                   !std::memcmp(code + offset + 6, store, sizeof store);
        };
        DWORD first, second;
        std::memcpy(&first, code + 2, sizeof first);
        std::memcpy(&second, code + 18, sizeof second);
        return check(0, 0xb9) && check(16, 0xba) && first == second + 15;
    }
} // namespace

bool intro::install(HMODULE engine, DWORD timestamp, spdlog::logger &log) {
    auto *site = reinterpret_cast<BYTE *>(engine) + (timestamp == 0x613a3c4f ? 0x4d91 : 0x4d61);
    if (!matches_option(site)) {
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
