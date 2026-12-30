#include "hooks/cutscene_bars.hpp"

#include <cstring>

bool cutscene_bars::install(HMODULE engine, DWORD stamp, spdlog::logger &log) {
    // Lyall's SUWSF patch: first aspect comparison, offset 7, JAE -> JBE.
    // All three 1.6.3 distributions share the same RVA for each renderer.
    DWORD rva;
    switch (stamp) {
        case 0x613a3c4f:
            rva = 0x72f82db;
            break;
        case 0x653939c5:
        case 0x6539372c:
        case 0x65393a07:
            rva = 0x72f1ae7;
            break;
        case 0x65393dac:
        case 0x65393a4f:
        case 0x65393bc8:
            rva = 0x72fab6b;
            break;
        default:
            return false;
    }
    auto          *site = reinterpret_cast<BYTE *>(engine) + rva;
    constexpr BYTE compare[] {0x0f, 0x2e, 0x05};
    constexpr BYTE scale[] {0x29, 0xf3, 0x0f, 0x59, 0x05};
    constexpr BYTE height[] {0x8b, 0x4f, 0x04, 0x0f, 0x57, 0xc9, 0xf3, 0x0f, 0x2a, 0xc9};
    BYTE           code[27];
    if (!ReadProcessMemory(GetCurrentProcess(), site, code, sizeof code, nullptr) ||
        std::memcmp(code, compare, sizeof compare) || std::memcmp(code + 8, scale, sizeof scale) ||
        std::memcmp(code + 17, height, sizeof height) || (code[7] != 0x73 && code[7] != 0x76)) {
        log.warn("Unrecognized cutscene aspect check. Leaving black bars unchanged.");
        return false;
    }
    if (code[7] == 0x76) {
        log.info("Cutscene black bar fix already applied");
        return true;
    }
    auto *branch = site + 7;
    DWORD old;
    if (!VirtualProtect(branch, 1, PAGE_EXECUTE_READWRITE, &old)) {
        log.warn("Could not modify cutscene aspect check");
        return false;
    }
    *branch = 0x76;
    DWORD ignored;
    if (!VirtualProtect(branch, 1, old, &ignored))
        log.warn("Could not restore cutscene page protection");
    if (!FlushInstructionCache(GetCurrentProcess(), branch, 1)) {
        log.warn("Could not flush cutscene instruction cache");
        return false;
    }
    log.info("Applied cutscene black bar fix");
    return true;
}
