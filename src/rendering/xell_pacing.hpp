#pragma once

#include <cstdint>

#include <bit>
#include <filesystem>
#include <iterator>
#include <xell/xell_d3d12.h>

#include <spdlog/logger.h>

namespace xell_pacing {
    // Standalone XeLL is Intel-only. The caller selects the adapter and keeps
    // the logger alive through shutdown. Serialize with the Present callbacks.
    class Context {
        HMODULE                           module {};
        decltype(&xellD3D12CreateContext) create {};
        decltype(&xellDestroyContext)     destroy {};
        decltype(&xellSetSleepMode)       configure {};
        decltype(&xellSleep)              sleep {};
        decltype(&xellAddMarkerData)      marker {};
        xell_context_handle_t             handle {};
        spdlog::logger                   *logger {};
        uint32_t                          frame {};
        unsigned                          interval {};
        enum class Phase { idle, simulation, render, present };
        Phase phase = Phase::idle;
        bool  failed {};

        template<typename T>
        bool resolve(const char *name, T &function) {
            function = std::bit_cast<T>(GetProcAddress(module, name));
            if (!function)
                logger->warn("XeLL: missing export {}", name);
            return function != nullptr;
        }

        bool check(xell_result_t result, const char *operation) {
            if (result >= 0)
                return true;
            failed = true;
            logger->warn("XeLL: {} failed ({})", operation, static_cast<int>(result));
            return false;
        }

        bool mark(xell_latency_marker_type_t type) {
            return check(marker(handle, frame, type), "marker");
        }

      public:
        Context()                           = default;
        Context(const Context &)            = delete;
        Context &operator=(const Context &) = delete;

        bool initialize(ID3D12Device *device, spdlog::logger &log) {
            if (!device || module)
                return false;
            wchar_t    path[32768];
            const auto length =
                GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
            if (!length || length >= std::size(path))
                return false;
            const auto dll = std::filesystem::path(path).parent_path() / L"libxell.dll";
            module =
                LoadLibraryExW(dll.c_str(),
                               nullptr,
                               LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (!module) {
                log.warn("XeLL: could not load libxell.dll ({})", GetLastError());
                return false;
            }
            logger = &log;
            xell_context_handle_t candidate {};
            if (!resolve("xellD3D12CreateContext", create) ||
                !resolve("xellDestroyContext", destroy) ||
                !resolve("xellSetSleepMode", configure) || !resolve("xellSleep", sleep) ||
                !resolve("xellAddMarkerData", marker) ||
                !check(create(device, &candidate), "create") || !candidate) {
                shutdown();
                return false;
            }
            handle = candidate;
            return true;
        }

        // Use the actual boundaries where available. With only a post-Present
        // callback, close the outstanding phases there in SDK order.
        void begin_render() {
            if (!failed && phase == Phase::simulation && mark(XELL_SIMULATION_END) &&
                mark(XELL_RENDERSUBMIT_START))
                phase = Phase::render;
        }

        void before_present() {
            begin_render();
            if (!failed && phase == Phase::render && mark(XELL_RENDERSUBMIT_END) &&
                mark(XELL_PRESENT_START))
                phase = Phase::present;
        }

        // After Present. The caller must drain GPU work before the first call
        // and interval changes; a device alone cannot fence the game's queues.
        bool next(unsigned intervalUs) {
            if (!handle || failed)
                return false;
            before_present();
            if (failed || (phase == Phase::present && !mark(XELL_PRESENT_END)))
                return false;
            phase = Phase::idle;
            if (!frame || interval != intervalUs) {
                xell_sleep_params_t params {};
                params.bLowLatencyMode   = 1;
                params.minimumIntervalUs = intervalUs;
                if (!check(configure(handle, &params), "sleep mode"))
                    return false;
                interval = intervalUs;
            }
            if (++frame == 0)
                ++frame;
            if (!check(sleep(handle, frame), "sleep") || !mark(XELL_SIMULATION_START))
                return false;
            phase = Phase::simulation;
            return true;
        }

        // Call explicitly after GPU idle, including after a failed next().
        void shutdown() {
            if (handle && !check(destroy(handle), "destroy"))
                return;
            if (module)
                FreeLibrary(module);
            module = nullptr;
            handle = nullptr;
            logger = nullptr;
            phase  = Phase::idle;
            frame  = 0;
            failed = false;
        }
    };
} // namespace xell_pacing
