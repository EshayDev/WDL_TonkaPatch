#pragma once

#include <d3d12.h>
#include <filesystem>
#include <sl.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <wrl/client.h>

#include <dxgi.h>

namespace spdlog {
    class logger;
}

namespace streamline {
    struct Wrapped {
        Microsoft::WRL::ComPtr<ID3D12Device> device;
        Microsoft::WRL::ComPtr<IDXGIFactory> factory;
    };

    struct Api {
        PFun_slGetNativeInterface *getNativeInterface {};
        PFun_slGetNewFrameToken   *getNewFrameToken {};
        PFun_slSetConstants       *setConstants {};
        PFun_slSetTagForFrame     *setTagForFrame {};
        PFun_slFreeResources      *freeResources {};
        PFun_slDLSSGSetOptions    *dlssgSetOptions {};
        PFun_slDLSSGGetState      *dlssgGetState {};
        PFun_slReflexSetOptions   *reflexSetOptions {};
        PFun_slReflexSleep        *reflexSleep {};
        PFun_slPCLSetMarker       *pclSetMarker {};
    };

    // Run on the startup worker before DXGI/D3D12 creation, never from DllMain.
    bool initialize(const std::filesystem::path &gameFolder, spdlog::logger &log);
    bool supported(LUID adapter, spdlog::logger &log);
    // Use the proxies for queue and swap chain creation. Inputs remain borrowed.
    bool wrap(ID3D12Device *device, IDXGIFactory *factory, Wrapped &out, spdlog::logger &log);
    // Available after wrap succeeds. Stop all callers and release proxies before shutdown.
    const Api *api();
    void       shutdown();
} // namespace streamline
