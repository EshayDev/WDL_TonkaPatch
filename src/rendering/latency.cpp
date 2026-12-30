#include "rendering/latency.hpp"

#include <cmath>
#include <cstring>

#include <bit>
#include <chrono>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <ffx_antilag2_dx12.h>
#include <memory>
#include <safetyhook.hpp>
#include <vector>
#include <wrl/client.h>

#include <spdlog/logger.h>

#include "rendering/frames.hpp"
#include "rendering/xell_pacing.hpp"

namespace {
    using Microsoft::WRL::ComPtr;
    namespace al = AMD::AntiLag2DX12;
    using Clock  = std::chrono::steady_clock;

    // NV_SET_SLEEP_MODE_PARAMS_V1 from NVIDIA's NVAPI SDK.
    struct SleepMode {
        UINT version = (1u << 16) | sizeof(SleepMode);
        BYTE lowLatency {}, boost {};
        UINT intervalUs {};
        BYTE optimizeMarkers {}, minQueueTime {}, reserved[30] {};
    };
    static_assert(sizeof(SleepMode) == 44 && offsetof(SleepMode, intervalUs) == 8);

    struct Reflex {
        int (*configure)(IUnknown *, SleepMode *);
        int (*sleep)(IUnknown *);
    };

    Reflex load_reflex() {
        HMODULE module = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module)
            return {};
        const auto query =
            std::bit_cast<void *(*)(UINT)>(GetProcAddress(module, "nvapi_QueryInterface"));
        if (query) {
            const auto init = std::bit_cast<int (*)()>(query(0x0150e828));
            Reflex     api {std::bit_cast<decltype(Reflex::configure)>(query(0xac1ca9e0)),
                            std::bit_cast<decltype(Reflex::sleep)>(query(0x852cd1d2))};
            if (init && api.configure && api.sleep && init() == 0)
                return api; // The plugin and its driver dispatch table live until exit.
        }
        FreeLibrary(module);
        return {};
    }

    double refresh_rate(HMONITOR monitor) {
        MONITORINFOEXW info {};
        info.cbSize = sizeof(info);
        if (!monitor || !GetMonitorInfoW(monitor, &info))
            return 0;
        // Preserve fractional rates: EnumDisplaySettings can report 179.98 as 179.
        UINT32 count {}, modes {};
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &count, &modes) == ERROR_SUCCESS) {
            std::vector<DISPLAYCONFIG_PATH_INFO> paths(count);
            std::vector<DISPLAYCONFIG_MODE_INFO> config(modes);
            if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,
                                   &count,
                                   paths.data(),
                                   &modes,
                                   config.data(),
                                   nullptr) == ERROR_SUCCESS) {
                paths.resize(count);
                for (const auto &path : paths) {
                    DISPLAYCONFIG_SOURCE_DEVICE_NAME name {};
                    name.header     = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                                       sizeof(name),
                                       path.sourceInfo.adapterId,
                                       path.sourceInfo.id};
                    const auto rate = path.targetInfo.refreshRate;
                    if (rate.Denominator && rate.Numerator &&
                        DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS &&
                        wcscmp(name.viewGdiDeviceName, info.szDevice) == 0)
                        return static_cast<double>(rate.Numerator) / rate.Denominator;
                }
            }
        }
        DEVMODEW mode {};
        mode.dmSize = sizeof(mode);
        return EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)
                   ? mode.dmDisplayFrequency
                   : 0;
    }

    unsigned output_limit(double hz) {
        const double fps = std::round(hz - 0.00028 * hz * hz);
        return fps > 1 ? static_cast<unsigned>(fps) : 0;
    }

    const Reflex &driver() {
        static const auto api = load_reflex();
        return api;
    }

    struct Pacing {
        std::shared_ptr<spdlog::logger> log;
        SafetyHookMid                   before, after;
        ComPtr<ID3D12Device>            device;
        al::Context                     amd {};
        bool                            lowLatency {}, vrr {}, antiLag {}, reflex {};
        xell_pacing::Context            intel {};
        bool                            xell {};
        unsigned                        xellInterval {};
        unsigned                        reflexInterval {};
        HMONITOR                        monitor {};
        unsigned                        cap {};
        Clock::time_point               refreshAt {};

        void stop_reflex() {
            SleepMode off {};
            driver().configure(device.Get(), &off);
            reflex = false;
        }

        void set_device(ID3D12Device *current) {
            if (xell) {
                frames::drain_queue();
                intel.shutdown();
                xell = false;
            }
            if (reflex)
                stop_reflex();
            if (antiLag) {
                al::DeInitialize(&amd);
                antiLag = false;
            }
            device = current;
            if (!device || !lowLatency)
                return;
            ComPtr<IDXGIFactory4> factory;
            ComPtr<IDXGIAdapter1> adapter;
            DXGI_ADAPTER_DESC1    desc {};
            if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
                FAILED(
                    factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) ||
                FAILED(adapter->GetDesc1(&desc))) {
                log->warn("Could not identify the DX12 adapter for low latency");
                return;
            }
            if (desc.VendorId == 0x8086) {
                xell         = intel.initialize(device.Get(), *log);
                xellInterval = ~0u;
            } else if (desc.VendorId == 0x1002) {
                amd     = {};
                antiLag = al::Initialize(&amd, device.Get()) == S_OK;
            } else if (desc.VendorId == 0x10de && driver().configure) {
                SleepMode mode {};
                mode.lowLatency = 1;
                reflexInterval  = 0;
                reflex          = driver().configure(device.Get(), &mode) == 0;
            }
            log->info("DX12 adapter {:#x}: Reflex {}, Anti-Lag 2 {}, XeLL {}",
                      desc.VendorId,
                      reflex,
                      antiLag,
                      xell);
            if (!reflex && !antiLag && !xell)
                log->warn("No native low-latency provider available. VRR target not enforced.");
        }

        void prepare(IDXGISwapChain *chain) {
            if (lowLatency && !frames::vendor_latency()) {
                ComPtr<ID3D12Device> current;
                if (FAILED(chain->GetDevice(IID_PPV_ARGS(&current))))
                    current.Reset();
                if (current.Get() != device.Get())
                    set_device(current.Get());
            }
            if (xell)
                intel.before_present();
            if (antiLag && frames::fsr_swapchain()) {
                // FCP's FidelityFX swapchain payload lets FSR mark both
                // real and interpolated presents for Anti-Lag 2.
                static constexpr GUID key {0x5083ae5b,
                                           0x8070,
                                           0x4fca,
                                           {0x8e, 0xe5, 0x35, 0x82, 0xdd, 0x36, 0x7d, 0x13}};
                struct Data {
                    al::Context *context;
                    bool         enabled;
                };
                const Data data {&amd, true};
                if (SUCCEEDED(chain->SetPrivateData(key, sizeof(data), &data)))
                    al::MarkEndOfFrameRendering(&amd);
            }
            if (!vrr)
                return;
            const auto now = Clock::now();
            if (now < refreshAt)
                return;
            refreshAt = now + std::chrono::seconds(2);
            DXGI_SWAP_CHAIN_DESC desc {};
            const HWND window = SUCCEEDED(chain->GetDesc(&desc)) ? desc.OutputWindow : nullptr;
            const auto output = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
            const auto limit  = output_limit(refresh_rate(output));
            if (output != monitor || limit != cap) {
                monitor = output;
                cap     = limit;
                log->info("DX12 VRR cap: {} FPS (0 = unknown refresh rate)", cap);
            }
        }

        void next(const frames::Presentation &frame) {
            // Unlike a vendor's own FG swapchain, standalone latency providers
            // see one call per real frame. Preserve half FPS in the interval.
            if (frame.vendor)
                return;
            const unsigned multiplier = frame.generated ? 2 : 1;
            const unsigned interval   = cap ? (1'000'000u * multiplier + cap / 2) / cap : 0;
            if (xell) {
                if ((interval != xellInterval && !frames::drain_queue()) || !intel.next(interval)) {
                    if (frames::drain_queue())
                        intel.shutdown();
                    xell = false;
                    log->warn("DX12 XeLL failed. Disabling XeLL.");
                } else {
                    xellInterval = interval;
                }
            }
            // Anti-Lag 2 accepts integer FPS only. Never round above the VRR target.
            if (antiLag && FAILED(al::Update(&amd, true, cap / multiplier))) {
                al::DeInitialize(&amd);
                antiLag = false;
                log->warn("DX12 Anti-Lag 2 update failed. Disabling Anti-Lag 2.");
            }
            if (reflex && interval != reflexInterval) {
                SleepMode mode {};
                mode.lowLatency = 1;
                mode.intervalUs = interval;
                if (driver().configure(device.Get(), &mode) == 0)
                    reflexInterval = interval;
                else {
                    stop_reflex();
                    log->warn("DX12 Reflex interval update failed. Disabling Reflex.");
                }
            }
            if (reflex && driver().sleep(device.Get()) != 0) {
                stop_reflex();
                log->warn("DX12 Reflex sleep failed. Disabling Reflex.");
            }
        }
    };
    Pacing *pacing {};
} // namespace

bool latency::install(
    HMODULE renderer, bool lowLatency, bool vrr, spdlog::logger &log, DWORD stamp) {
    if (!renderer || pacing)
        return false;
    constexpr BYTE expected[] {0x48, 0x8b, 0x0c, 0x07, 0x48, 0x8b, 0x01, 0x44, 0x89, 0xe2, 0x41,
                               0x89, 0xe8, 0xff, 0x50, 0x40, 0x89, 0xc3, 0x89, 0x44, 0x24, 0x5c};
    auto *code = reinterpret_cast<BYTE *>(renderer) + (stamp == 0x613a3c4f ? 0x777993e : 0x777c1ce);
    BYTE  actual[sizeof expected];
    if (!ReadProcessMemory(GetCurrentProcess(), code, actual, sizeof actual, nullptr) ||
        std::memcmp(actual, expected, sizeof expected)) {
        log.warn("Unknown DX12 Present site. Skipping frame pacing.");
        return false;
    }
    pacing             = new Pacing;
    pacing->log        = log.clone("pacing");
    pacing->lowLatency = lowLatency;
    pacing->vrr        = vrr;
    pacing->after      = safetyhook::create_mid(code + 16, [](SafetyHookContext &) {
        pacing->next(frames::after_present(pacing->cap));
    });
    if (pacing->after)
        pacing->before = safetyhook::create_mid(code + 7, [](SafetyHookContext &ctx) {
            auto *chain = reinterpret_cast<IDXGISwapChain *>(ctx.rcx);
            pacing->prepare(chain);
            frames::present(chain);
        });
    if (!pacing->before) {
        pacing->after.reset();
        log.warn("Could not attach DX12 frame pacing");
        return false;
    }
    return true;
}
