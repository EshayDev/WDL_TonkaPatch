#include "rendering/streamline.hpp"

#include <atomic>
#include <mutex>
#include <sl_security.h>

#include <spdlog/logger.h>

namespace {
    struct Runtime {
        HMODULE                    library {};
        PFun_slInit               *init {};
        PFun_slShutdown           *shutdown {};
        PFun_slIsFeatureSupported *supported {};
        PFun_slSetD3DDevice       *setDevice {};
        PFun_slUpgradeInterface   *upgrade {};
        PFun_slGetFeatureFunction *getFunction {};
        streamline::Api            api {};
    };
    Runtime           runtime;
    std::mutex        lifecycle;
    std::atomic<bool> ready {};

    bool check(sl::Result result, const char *step, spdlog::logger &log) {
        if (result == sl::Result::eOk)
            return true;
        log.warn("Streamline: {} failed (result {})", step, static_cast<int>(result));
        return false;
    }

    bool resolve(Runtime &r, spdlog::logger &log) {
        auto load = [&]<typename T>(const char *name, T *&fn) {
            fn = reinterpret_cast<T *>(GetProcAddress(r.library, name));
            if (!fn)
                log.warn("Streamline: missing export {}", name);
            return fn != nullptr;
        };
        return load("slInit", r.init) && load("slShutdown", r.shutdown) &&
               load("slIsFeatureSupported", r.supported) && load("slSetD3DDevice", r.setDevice) &&
               load("slUpgradeInterface", r.upgrade) &&
               load("slGetFeatureFunction", r.getFunction) &&
               load("slGetNativeInterface", r.api.getNativeInterface) &&
               load("slGetNewFrameToken", r.api.getNewFrameToken) &&
               load("slSetConstants", r.api.setConstants) &&
               load("slSetTagForFrame", r.api.setTagForFrame) &&
               load("slFreeResources", r.api.freeResources);
    }

    bool features(streamline::Api &api, spdlog::logger &log) {
        auto load = [&]<typename T>(sl::Feature feature, const char *name, T *&fn) {
            void *address = nullptr;
            if (!check(runtime.getFunction(feature, name, address), name, log))
                return false;
            fn = reinterpret_cast<T *>(address);
            return fn != nullptr;
        };
        return load(sl::kFeatureDLSS_G, "slDLSSGSetOptions", api.dlssgSetOptions) &&
               load(sl::kFeatureDLSS_G, "slDLSSGGetState", api.dlssgGetState) &&
               load(sl::kFeatureReflex, "slReflexSetOptions", api.reflexSetOptions) &&
               load(sl::kFeatureReflex, "slReflexSleep", api.reflexSleep) &&
               load(sl::kFeaturePCL, "slPCLSetMarker", api.pclSetMarker);
    }

    bool query(LUID adapter, spdlog::logger &log) {
        sl::AdapterInfo info {};
        info.deviceLUID            = reinterpret_cast<uint8_t *>(&adapter);
        info.deviceLUIDSizeInBytes = sizeof(adapter);
        return runtime.library &&
               check(runtime.supported(sl::kFeatureDLSS_G, info), "DLSS-G support", log) &&
               check(runtime.supported(sl::kFeatureReflex, info), "Reflex support", log);
    }

    template<typename T>
    bool upgrade(T *native, Microsoft::WRL::ComPtr<T> &proxy, spdlog::logger &log) {
        void *value = native;
        if (!check(runtime.upgrade(&value), "slUpgradeInterface", log))
            return false;
        // A disabled interposer returns success without producing a new COM reference.
        if (!value || value == native) {
            log.warn("Streamline: interface was not upgraded");
            return false;
        }
        proxy.Attach(static_cast<T *>(value));
        return true;
    }
} // namespace

bool streamline::initialize(const std::filesystem::path &gameFolder, spdlog::logger &log) {
    std::lock_guard lock(lifecycle);
    if (runtime.library)
        return true;
    const auto folder = gameFolder / L"streamline";
    const auto dll    = folder / L"sl.interposer.dll";
    if (!folder.is_absolute() || GetModuleHandleW(L"sl.interposer.dll")) {
        log.warn("Streamline: expected an absolute path and no existing interposer");
        return false;
    }
    // NGX uses ordinary NVIDIA Authenticode (verified during staging), not the
    // secondary signature required by sl_security.h for Streamline modules.
    if (GetFileAttributesW((folder / L"nvngx_dlssg.dll").c_str()) == INVALID_FILE_ATTRIBUTES) {
        log.warn("Streamline: missing streamline/nvngx_dlssg.dll");
        return false;
    }
    for (const auto *name : {L"sl.interposer.dll",
                             L"sl.common.dll",
                             L"sl.dlss_g.dll",
                             L"sl.reflex.dll",
                             L"sl.pcl.dll"}) {
        const auto file = folder / name;
        if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES ||
            !sl::security::verifyEmbeddedSignature(file.c_str())) {
            log.warn("Streamline: missing or unverified streamline/{}", file.filename().string());
            return false;
        }
    }
    Runtime candidate;
    candidate.library =
        LoadLibraryExW(dll.c_str(),
                       nullptr,
                       LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!candidate.library) {
        log.warn("Streamline: failed to load interposer (error {})", GetLastError());
        return false;
    }
    // Streamline initializes NGX first. Its search list must also include
    // Legion's nvngx_dlss.dll, or the later native SR query can return 0.
    const wchar_t        *paths[] {folder.c_str(), gameFolder.c_str()};
    constexpr sl::Feature requested[] {sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL};
    sl::Preferences       prefs {};
    prefs.pathsToPlugins    = paths;
    prefs.numPathsToPlugins = std::size(paths);
    prefs.featuresToLoad    = requested;
    prefs.numFeaturesToLoad = std::size(requested);
    // Streamline initializes NGX before Legion's native DLSS pass. Use the same
    // application ID that the DX12 renderer passes to NVSDK_NGX_D3D12_Init
    // (NGX manager +8 on all four supported builds), not a separate project.
    prefs.applicationId     = 0x05f9ba97;
    prefs.renderAPI         = sl::RenderAPI::eD3D12;
    // Replace the default flags: no OTA downloads or externally cached plugins.
    prefs.flags = sl::PreferenceFlags::eUseManualHooking |
                  sl::PreferenceFlags::eDisableCLStateTracking |
                  sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    if (!resolve(candidate, log) || !check(candidate.init(prefs, sl::kSDKVersion), "slInit", log)) {
        FreeLibrary(candidate.library);
        return false;
    }
    runtime = candidate;
    log.info("Streamline: initialized D3D12 manual hooking for DLSS-G and Reflex");
    return true;
}

bool streamline::supported(LUID adapter, spdlog::logger &log) {
    std::lock_guard lock(lifecycle);
    return query(adapter, log);
}

bool streamline::wrap(ID3D12Device   *device,
                      IDXGIFactory   *factory,
                      Wrapped        &out,
                      spdlog::logger &log) {
    std::lock_guard lock(lifecycle);
    if (!device || !factory || ready || !query(device->GetAdapterLuid(), log))
        return false;
    Wrapped proxies;
    if (!check(runtime.setDevice(device), "slSetD3DDevice", log) || !features(runtime.api, log) ||
        !upgrade(device, proxies.device, log) || !upgrade(factory, proxies.factory, log))
        return false;
    out   = std::move(proxies);
    ready = true;
    log.info("Streamline: DLSS-G and Reflex available on the game device");
    return true;
}

const streamline::Api *streamline::api() {
    return ready ? &runtime.api : nullptr;
}

void streamline::shutdown() {
    std::lock_guard lock(lifecycle);
    if (!runtime.library)
        return;
    ready = false;
    runtime.shutdown();
    FreeLibrary(runtime.library);
    runtime = {};
}
