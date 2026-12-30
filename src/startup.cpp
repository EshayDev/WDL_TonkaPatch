#include "startup.hpp"

#include <cstring>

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
    bool known_renderer(DWORD timestamp, DWORD size) {
        constexpr struct {
            DWORD timestamp, size;
        } builds[] = {
            {0x613a3c4f, 0x24e38000}, // 2021 DX12
            {0x653939c5, 0x22a0b000},
            {0x65393dac, 0x241f7000}, // Steam
            {0x6539372c, 0x234f6000},
            {0x65393a4f, 0x21195000}, // Ubisoft
            {0x65393a07, 0x25579000},
            {0x65393bc8, 0x2457c000}, // Ubisoft+
        };
        for (const auto &build : builds)
            if (build.timestamp == timestamp && build.size == size)
                return true;
        return false;
    }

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

    constexpr const char *modules[] = {"DuniaDemo_clang_64_dx11.dll",
                                       "DuniaDemo_clang_64_dx12.dll",
                                       "DuniaDemo_clang_64_dx11_plus.dll",
                                       "DuniaDemo_clang_64_dx12_plus.dll"};
    bool    installed = false, cursor = false, introPending = false, waitPending = false;
    HMODULE renderer = nullptr;
    for (;;) {
        const auto ms      = GetTickCount64() - start;
        const bool visible = ours(FindWindowW(L"NomadSplash", nullptr));
        if (!installed) {
            for (const auto *module : modules) {
                if (!GetModuleHandleExA(0, module, &renderer))
                    continue;
                const auto *base = reinterpret_cast<const BYTE *>(renderer);
                const auto *dos  = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
                const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
                const auto  stamp = nt->FileHeader.TimeDateStamp;
                const auto  size  = nt->OptionalHeader.SizeOfImage;
                // Ignore the small DX11 stub, which can coexist with DX12.
                if (size < 0x1000000) {
                    FreeLibrary(renderer);
                    renderer = nullptr;
                    continue;
                }
                installed = true;
                if (!known_renderer(stamp, size)) {
                    log.warn("Unknown renderer. Keeping native behaviour.");
                    break;
                }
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
                    introPending = intro::install(renderer, stamp, log);
                if (std::strstr(module, "dx12")) {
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
                                          dlss::install(renderer, stamp, graphics, log);
                    const auto method   = graphics.upscaler;
                    const bool attached = scaling &&
                                          upscale::install(renderer, method, graphics.quality, log);
                    const bool replacement = method != Upscaler::DLSS;
                    if (attached) {
                        if (replacement && !temporal_params::install(renderer, stamp)) {
                            log.warn(
                                "Local temporal parameters unavailable. Keeping the native adapter check.");
                        } else if (temporal_gate::install(renderer, stamp, log, replacement)) {
                            log.info("Temporal AA selected by ASI. NVIDIA runtime required: {}",
                                     !replacement);
                        }
                    }
                    if (!attached)
                        generation = Upscaler::Off;
                    const bool pacing   = scaling &&
                                          latency::install(renderer, true, true, log, stamp);
                    const bool srCamera = attached && replacement;
                    if (pacing && (srCamera || generation != Upscaler::Off))
                        frames::install(renderer, stamp, log, generation, srCamera);
                }
                if (settings.removeCutsceneBars)
                    cutscene_bars::install(renderer, stamp, log);
                if (settings.unlockFrameRate)
                    frame_limits::install(renderer, stamp, log);
                if (settings.freeStartupCursor)
                    cursor = startup_cursor::install(renderer, log);
                if (stamp == 0x613a3c4f && size == 0x24e38000) {
                    if (settings.skipOnlineWait)
                        waitPending = online_wait::install(renderer, log);
                } else if (settings.skipOnlineWait)
                    log.warn("Skip Online Wait not supported on this renderer");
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
