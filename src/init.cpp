#include "init.hpp"

#include <Windows.h>

#include "config/settings.hpp"
#include "startup.hpp"

namespace {
    DWORD WINAPI run(void *module) {
        try {
            wchar_t    path[32768];
            const auto size = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
            if (size && size < ARRAYSIZE(path)) {
                const std::filesystem::path exe(path);
                const auto name = exe.filename();
                if (!_wcsicmp(name.c_str(), L"WatchDogsLegion.exe") ||
                    !_wcsicmp(name.c_str(), L"WatchDogs_64.exe") ||
                    !_wcsicmp(name.c_str(), L"WatchDogs_64_dx12.exe")) {
                    const auto folder   = exe.parent_path();
                    const auto settings = config::read(folder / L"WDL_TonkaPatch.ini");
                    if (settings.logging || settings.freeStartupCursor || settings.skipIntro ||
                        settings.skipOnlineWait || settings.removeCutsceneBars ||
                        settings.unlockFrameRate || settings.graphics())
                        startup::run(folder / L"WDL_TonkaPatch.log", settings);
                }
            }
        } catch (...) {
            OutputDebugStringA("WDL_TonkaPatch startup failed");
        }
        FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
    }
} // namespace

void init::install() {
    HMODULE self;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&run),
                            &self))
        return;
    if (HANDLE thread = CreateThread(nullptr, 0, run, self, 0, nullptr))
        CloseHandle(thread);
    else
        FreeLibrary(self);
}
