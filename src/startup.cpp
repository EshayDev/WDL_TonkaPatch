#include "startup.hpp"

#include <Windows.h>

#include <spdlog/logger.h>
#include <spdlog/sinks/basic_file_sink.h>

#include "hooks/cutscene_bars.hpp"
#include "hooks/frame_limits.hpp"
#include "hooks/intro.hpp"
#include "hooks/online_wait.hpp"
#include "hooks/startup_cursor.hpp"
#include "plugin_info.hpp"
#include "rendering/dlss.hpp"
#include "rendering/frames.hpp"
#include "rendering/latency.hpp"
#include "rendering/streamline.hpp"
#include "rendering/temporal_gate.hpp"
#include "rendering/temporal_params.hpp"
#include "rendering/upscale.hpp"

namespace {
    bool ours(HWND window) {
        DWORD pid = 0;
        return window && GetWindowThreadProcessId(window, &pid) && pid == GetCurrentProcessId();
    }
} // namespace

void startup::run(const std::filesystem::path &path, const config::Settings &settings) {
    const auto     start = GetTickCount64();
    spdlog::logger log("startup");
    if (settings.logging) {
        try {
            log.sinks().push_back(
                std::make_shared<spdlog::sinks::basic_file_sink_mt>(path.native(), true));
        } catch (const spdlog::spdlog_ex &) {
            OutputDebugStringA("WDL_TonkaPatch could not open the log");
        }
    }
    log.flush_on(spdlog::level::info);
    log.info("{} {} initialized", plugin::output_name, plugin::version::string);
    using config::Upscaler;
    auto generation = settings.frameMethod;
    if (!settings.freeStartupCursor && !settings.skipIntro && !settings.skipOnlineWait &&
        !settings.removeCutsceneBars && !settings.unlockFrameRate && !settings.graphics())
        return;

    // The older launchers use shorter module names. The unsuffixed DLL is DX11.
    constexpr struct {
        const char *name;
        bool        dx12;
    } modules[] = {{"DuniaDemo_clang_64_dx11.dll", false},
                   {"DuniaDemo_clang_64_dx12.dll", true},
                   {"DuniaDemo_clang_64_dx11_plus.dll", false},
                   {"DuniaDemo_clang_64_dx12_plus.dll", true},
                   {"DuniaDemo_64.dll", false},
                   {"DuniaDemo_64_dx12.dll", true}};
    bool    installed = false, cursor = false, introPending = false, waitPending = false;
    HMODULE renderer = nullptr;
    for (;;) {
        const auto ms      = GetTickCount64() - start;
        const bool visible = ours(FindWindowW(L"NomadSplash", nullptr));
        if (!installed) {
            for (const auto &[module, dx12] : modules) {
                if (!GetModuleHandleExA(0, module, &renderer))
                    continue;
                const auto *base = reinterpret_cast<const BYTE *>(renderer);
                const auto *dos  = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
                const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
                const auto  size = nt->OptionalHeader.SizeOfImage;
                // Ignore the small DX11 stub, which can coexist with DX12.
                if (size < 0x1000000) {
                    FreeLibrary(renderer);
                    renderer = nullptr;
                    continue;
                }
                installed = true;
                log.info("Renderer: {}", module);
                HMODULE self;
                if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN |
                                            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                        reinterpret_cast<LPCWSTR>(&run),
                                        &self)) {
                    FreeLibrary(renderer);
                    return;
                }
                // Startup options are consumed while Streamline is still verifying plugins.
                if (settings.skipIntro)
                    introPending = intro::install(renderer, log);
                if (dx12) {
                    if (generation == Upscaler::DLSS &&
                        !streamline::initialize(path.parent_path(), log))
                        generation = Upscaler::Off;
                    auto graphics = settings;
                    // FG still needs the engine's temporal inputs at native resolution.
                    if (graphics.upscaler == Upscaler::Off && generation != Upscaler::Off) {
                        graphics.upscaler = generation;
                        graphics.quality  = config::Quality::Native;
                    }
                    const bool scaling  = graphics.upscaler != Upscaler::Off &&
                                          dlss::install(renderer, graphics, log);
                    const auto method   = graphics.upscaler;
                    const bool attached = scaling &&
                                          upscale::install(renderer, method, graphics.quality, log);
                    const bool replacement = method != Upscaler::DLSS;
                    if (attached) {
                        if (replacement && !temporal_params::install(renderer)) {
                            log.warn(
                                "Local temporal parameters unavailable. Keeping the native adapter check.");
                        } else if (temporal_gate::install(renderer, log, replacement)) {
                            log.info("Temporal AA selected by ASI. NVIDIA runtime required: {}",
                                     !replacement);
                        }
                    }
                    if (!attached)
                        generation = Upscaler::Off;
                    const bool pacing   = scaling && latency::install(renderer, true, true, log);
                    const bool srCamera = attached && replacement;
                    if (pacing && (srCamera || generation != Upscaler::Off))
                        frames::install(renderer, log, generation, srCamera);
                }
                if (settings.removeCutsceneBars)
                    cutscene_bars::install(renderer, log);
                if (settings.unlockFrameRate)
                    frame_limits::install(renderer, log);
                if (settings.freeStartupCursor)
                    cursor = startup_cursor::install(renderer, log);
                if (settings.skipOnlineWait)
                    waitPending = online_wait::install(renderer, log);
                break;
            }
        }
        if (introPending)
            introPending = intro::update(ms >= 90000, log);
        if (waitPending)
            waitPending = online_wait::update(ms >= 90000, log);
        if (cursor)
            cursor = startup_cursor::update(start, visible, log);
        if (ms >= 90000 || (installed && !cursor && !introPending && !waitPending))
            break;
        Sleep(50);
    }
    if (renderer)
        FreeLibrary(renderer);
}
