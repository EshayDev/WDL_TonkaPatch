#include "hooks/cutscene_bars.hpp"

#include "game/addresses.hpp"

bool cutscene_bars::install(HMODULE engine, spdlog::logger &log) {
    // Lyall's SUWSF patch: first aspect comparison, JAE -> JBE.
    auto *branch = game::find(engine, game::cutscene_aspect);
    if (!branch || (*branch != 0x73 && *branch != 0x76)) {
        log.warn("Unrecognized cutscene aspect check. Leaving black bars unchanged.");
        return false;
    }
    if (*branch == 0x76) {
        log.info("Cutscene black bar fix already applied");
        return true;
    }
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
