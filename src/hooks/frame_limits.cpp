#include "hooks/frame_limits.hpp"

#include <cstring>

#include <safetyhook.hpp>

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

    template<size_t N>
    bool matches_limit(const BYTE *site, const BYTE (&expected)[N]) {
        BYTE actual[N];
        return ReadProcessMemory(GetCurrentProcess(), site, actual, N, nullptr) &&
               !std::memcmp(actual, expected, N);
    }
} // namespace

void frame_limits::install(HMODULE engine, DWORD stamp, spdlog::logger &log) {
    constexpr struct {
        DWORD stamp, limit, compare, yield, intervalRva;
    } builds[] {{0x613a3c4f, 0x679ac6f, 0x762f868, 0x762fa89, 0x9e507ec},
                {0x653939c5, 0x679bc0f, 0x75fb2c8, 0x75fb4aa, 0x9dc880c},
                {0x6539372c, 0x679bc0f, 0x75fb2c8, 0x75fb4aa, 0x9dc880c},
                {0x65393a07, 0x679bc0f, 0x75fb2c8, 0x75fb4aa, 0x9dc880c},
                {0x65393dac, 0x679d00f, 0x76320f8, 0x7632319, 0x9e5780c},
                {0x65393a4f, 0x679d00f, 0x76320f8, 0x7632319, 0x9e5780c},
                {0x65393bc8, 0x679d00f, 0x76320f8, 0x7632319, 0x9e5780c}};
    auto *base = reinterpret_cast<BYTE *>(engine);
    for (const auto &build : builds) {
        if (build.stamp != stamp)
            continue;
        constexpr BYTE selector[] {0xb8, 30, 0, 0,    0,    0x80, 0xbe, 0x3c, 2,
                                   0,    0,  0, 0x75, 0xde, 0x80, 0xbe, 5,    2,
                                   0,    0,  0, 0x89, 0xf8, 0x75, 0xd3};
        constexpr BYTE elapsed[] {0x0f, 0x2e, 5};
        constexpr BYTE branch[] {0x0f, 0x83};
        constexpr BYTE interval[] {0x89, 0x88, 0x08, 0x3d}; // 1/30 s
        constexpr BYTE update[] {0x48, 0x8b, 0x44, 0x24, 0x20, 0x48, 0x89, 0x86, 0x88, 2, 0, 0};
        auto          *compare = base + build.compare;
        auto          *target  = base + build.yield;
        DWORD          constant, distance;
        if (!matches_limit(base + build.limit, selector) || !matches_limit(compare, elapsed) ||
            !matches_limit(compare + 7, branch) ||
            !ReadProcessMemory(GetCurrentProcess(), compare + 3, &constant, 4, nullptr) ||
            constant != build.intervalRva - build.compare - 7 ||
            !matches_limit(base + build.intervalRva, interval) ||
            !ReadProcessMemory(GetCurrentProcess(), compare + 9, &distance, 4, nullptr) ||
            distance != build.yield - build.compare - 13 || !matches_limit(target + 16, update)) {
            log.warn("Unrecognized frame limiter. Keeping native limits.");
            return;
        }
        yieldAddress = reinterpret_cast<uintptr_t>(target);
        limitHook =
            new SafetyHookMid(safetyhook::create_mid(base + build.limit + 5, clear_forced_limit));
        renderHook = new SafetyHookMid(safetyhook::create_mid(compare, skip_render_wait));
        log.info("30 FPS overrides: frame timer={}, renderer={}",
                 bool(*limitHook),
                 bool(*renderHook));
        return;
    }
}
