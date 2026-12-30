#include "rendering/dlss_fg.hpp"

#include <cmath>

#include <DirectXMath.h>
#include <bit>

#include "rendering/streamline.hpp"

namespace {
    using namespace DirectX;
    using Microsoft::WRL::ComPtr;
    using fsr_fg::Camera;

    const sl::ViewportHandle viewport(0);
    spdlog::logger          *logger {};
    sl::FrameToken          *token {};
    Camera                   previous {};
    sl::Extent               outputSize {};
    bool                     rendering {}, enabled {}, prepared {};
    unsigned                 warnings {}, minDimension {};
    unsigned                 configuredCap {};

    bool check(sl::Result result, const char *step) {
        if (result == sl::Result::eOk)
            return true;
        if (warnings++ < 12)
            logger->warn("DLSS-G: {} failed (result {})", step, int(result));
        return false;
    }

    void mark(sl::PCLMarker marker) {
        if (token)
            check(streamline::api()->pclSetMarker(marker, *token), "Reflex marker");
    }

    bool generation(bool on) {
        if (enabled == on)
            return true;
        sl::DLSSGOptions options {};
        options.mode                = on ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
        options.numFramesToGenerate = 1;
        options.flags               = sl::DLSSGFlags::eRetainResourcesWhenOff;
        if (!check(streamline::api()->dlssgSetOptions(viewport, options), "options"))
            return false;
        enabled = on;
        return true;
    }

    sl::float4x4 matrix(FXMMATRIX m) {
        XMFLOAT4X4 values;
        XMStoreFloat4x4(&values, m);
        return std::bit_cast<sl::float4x4>(values);
    }

    XMMATRIX projection(const Camera &c) {
        // Legion uses column vectors. Streamline and DirectXMath use row vectors.
        auto m = std::bit_cast<XMFLOAT4X4>(c.projection);
        // The main perspective camera is centered. Jitter is supplied separately in pixels.
        m._13 = m._23 = 0;
        return XMMatrixTranspose(XMLoadFloat4x4(&m));
    }

    XMMATRIX rotation(const Camera &c) {
        return XMMatrixTranspose(XMMatrixSet(c.right[0],
                                             c.right[1],
                                             c.right[2],
                                             0,
                                             c.up[0],
                                             c.up[1],
                                             c.up[2],
                                             0,
                                             -c.forward[0],
                                             -c.forward[1],
                                             -c.forward[2],
                                             0,
                                             0,
                                             0,
                                             0,
                                             1));
    }

    sl::float3 vector3(const float *v) {
        return {v[0], v[1], v[2]};
    }

    bool constants(const upscale::Frame &f, const Camera &c) {
        for (unsigned i = 0; i < 3; ++i)
            if (!std::isfinite(c.position[i]) || !std::isfinite(c.right[i]) ||
                !std::isfinite(c.up[i]) || !std::isfinite(c.forward[i]))
                return false;
        const bool reset        = f.reset || !enabled || f.deltaMs > 250.f;
        const auto proj         = projection(c);
        const auto inv          = XMMatrixInverse(nullptr, proj);
        auto       reprojection = XMMatrixIdentity();
        if (!reset) {
            // Work relative to the current camera instead of inverting a translated world
            // matrix. This preserves small camera motion far from the world's origin.
            const auto delta         = XMMatrixTranslation(c.position[0] - previous.position[0],
                                                           c.position[1] - previous.position[1],
                                                           c.position[2] - previous.position[2]);
            const auto screenToWorld = XMMatrixInverse(nullptr, rotation(c) * proj);
            reprojection = screenToWorld * delta * rotation(previous) * projection(previous);
        }
        const auto reverse = XMMatrixInverse(nullptr, reprojection);
        if (XMMatrixIsNaN(inv) || XMMatrixIsInfinite(inv) || XMMatrixIsNaN(reverse) ||
            XMMatrixIsInfinite(reverse))
            return false;

        sl::Constants data {};
        data.cameraViewToClip      = matrix(proj);
        data.clipToCameraView      = matrix(inv);
        data.clipToLensClip        = matrix(XMMatrixIdentity());
        data.clipToPrevClip        = matrix(reprojection);
        data.prevClipToClip        = matrix(reverse);
        data.cameraPos             = vector3(c.position);
        data.cameraRight           = vector3(c.right);
        data.cameraUp              = vector3(c.up);
        data.cameraFwd             = vector3(c.forward);
        data.cameraNear            = c.nearPlane;
        data.cameraFar             = c.farPlane;
        data.cameraFOV             = c.verticalFov;
        data.cameraAspectRatio     = c.projection[5] / c.projection[0];
        data.cameraPinholeOffset   = {0, 0};
        data.jitterOffset          = {f.jitterX, f.jitterY};
        data.mvecScale             = {f.motionScaleX / f.width, f.motionScaleY / f.height};
        data.depthInverted         = f.invertedDepth ? sl::eTrue : sl::eFalse;
        data.cameraMotionIncluded  = sl::eTrue;
        data.motionVectors3D       = sl::eFalse;
        data.motionVectorsJittered = f.jitteredMotion ? sl::eTrue : sl::eFalse;
        data.motionVectorsDilated  = f.lowResMotion ? sl::eFalse : sl::eTrue;
        data.reset                 = reset ? sl::eTrue : sl::eFalse;
        return check(streamline::api()->setConstants(data, *token, viewport), "constants");
    }

    bool tag(const upscale::Frame &f) {
        const sl::Extent depthSize {0, 0, f.width, f.height};
        const sl::Extent mvSize = f.lowResMotion ? depthSize
                                                 : sl::Extent {0, 0, f.outputWidth, f.outputHeight};
        const auto       depthDesc = f.depth->GetDesc();
        const auto       mvDesc    = f.motion->GetDesc();
        if (depthDesc.Width < depthSize.width || depthDesc.Height < depthSize.height ||
            mvDesc.Width < mvSize.width || mvDesc.Height < mvSize.height)
            return false;
        // Legion may reuse the NGX inputs before Present. Let SL record copies and restore
        // their original states on this command list, not on a separate presentation queue.
        const auto            state = f.inputState;
        constexpr auto        now   = sl::ResourceLifecycle::eOnlyValidNow;
        sl::Resource          depth(sl::ResourceType::eTex2d, f.depth, state);
        sl::Resource          motion(sl::ResourceType::eTex2d, f.motion, state);
        const sl::ResourceTag tags[] {{&depth, sl::kBufferTypeDepth, now, &depthSize},
                                      {&motion, sl::kBufferTypeMotionVectors, now, &mvSize}};
        return check(streamline::api()->setTagForFrame(*token, viewport, tags, 2, f.commands),
                     "tag inputs");
    }
} // namespace

namespace dlss_fg {
    bool create(IDXGIFactory               *factory,
                ID3D12CommandQueue         *queue,
                const DXGI_SWAP_CHAIN_DESC &desc,
                IDXGISwapChain            **out,
                spdlog::logger             &log) {
        ComPtr<ID3D12Device> device;
        if (!factory || !queue || !out || !desc.OutputWindow || logger ||
            queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT ||
            FAILED(queue->GetDevice(IID_PPV_ARGS(&device))))
            return false;
        streamline::Wrapped wrapped;
        if (!streamline::wrap(device.Get(), factory, wrapped, log))
            return false;
        const auto       *api = streamline::api();
        sl::DLSSGState    state {};
        sl::ReflexOptions reflex {};
        reflex.mode = sl::ReflexMode::eLowLatency;
        if (api->dlssgGetState(viewport, state, nullptr) != sl::Result::eOk ||
            !state.numFramesToGenerateMax || api->reflexSetOptions(reflex) != sl::Result::eOk) {
            log.warn("DLSS-G: unavailable or Reflex initialization failed");
            return false;
        }

        // SL's DXGI factory accepts the original game queue and obtains its device via
        // GetDevice. Creating a second queue here would break ordering with game submissions.
        auto                    copy = desc;
        ComPtr<IDXGISwapChain>  swap;
        const auto              hr = wrapped.factory->CreateSwapChain(queue, &copy, &swap);
        ComPtr<IDXGISwapChain3> modern;
        if (FAILED(hr) || !swap || FAILED(swap.As(&modern))) {
            api->reflexSetOptions(sl::ReflexOptions {});
            log.warn("DLSS-G: proxy swap chain creation failed ({:#x})", unsigned(hr));
            return false;
        }
        minDimension = state.minWidthOrHeight;
        logger       = &log;
        *out         = swap.Detach();
        log.info("DLSS-G: swap chain created with Reflex, 2x generation (max {}x)",
                 state.numFramesToGenerateMax + 1);
        return true;
    }

    bool update_cap(unsigned outputFps) {
        const auto *api = streamline::api();
        if (!logger || !api)
            return false;
        if (configuredCap != outputFps) {
            // Give Reflex the output interval. DLSS-G handles the multiplier, so
            // the same cap also applies at full rate in non-interpolated menus.
            sl::ReflexOptions options {};
            options.mode = sl::ReflexMode::eLowLatency;
            options.frameLimitUs =
                outputFps ? static_cast<uint32_t>(std::lround(1'000'000. / outputFps)) : 0;
            if (!check(api->reflexSetOptions(options), "Reflex frame limit"))
                return false;
            configuredCap = outputFps;
            logger->info("Reflex: {} FPS output cap ({} us)", outputFps, options.frameLimitUs);
        }
        return configuredCap != 0;
    }

    void begin_frame() {
        if (!logger || token || !streamline::api())
            return;
        const auto *api = streamline::api();
        if (!check(api->getNewFrameToken(token, nullptr), "frame token") || !token) {
            token = nullptr;
            return;
        }
        check(api->reflexSleep(*token), "Reflex sleep");
        mark(sl::PCLMarker::eSimulationStart);
    }

    void begin_render() {
        if (rendering)
            return;
        begin_frame();
        if (!token)
            return;
        mark(sl::PCLMarker::eSimulationEnd);
        mark(sl::PCLMarker::eRenderSubmitStart);
        rendering = true;
    }

    bool prepare(const upscale::Frame &f, const Camera &c, spdlog::logger &) {
        begin_render();
        if (!token || !f.commands || !f.depth || !f.motion || !f.width || !f.height ||
            f.width > f.outputWidth || f.height > f.outputHeight || f.outputWidth < minDimension ||
            f.outputHeight < minDimension ||
            !(c.nearPlane > 0 && c.farPlane > c.nearPlane && std::isfinite(c.farPlane) &&
              c.verticalFov > 0 && c.verticalFov < XM_PI && c.projection[0] > 0 &&
              c.projection[5] > 0) ||
            !std::isfinite(f.motionScaleX) || !std::isfinite(f.motionScaleY) ||
            !std::isfinite(f.jitterX) || !std::isfinite(f.jitterY) || !constants(f, c) ||
            !generation(true) || !tag(f)) {
            disable();
            return false;
        }
        previous   = c;
        outputSize = {0, 0, f.outputWidth, f.outputHeight};
        prepared   = true;
        return true;
    }

    bool set_hudless(ID3D12Resource *color, spdlog::logger &log) {
        const auto *api = streamline::api();
        if (!prepared || !token || !api)
            return false;

        // The capture survives Present, so SL needs no copy or open command list.
        constexpr auto lifetime = sl::ResourceLifecycle::eValidUntilPresent;
        if (color) {
            const auto desc = color->GetDesc();
            if (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
                desc.Width == outputSize.width && desc.Height == outputSize.height &&
                desc.DepthOrArraySize == 1 && desc.SampleDesc.Count == 1 &&
                !(desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) &&
                (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                 desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM)) {
                sl::Resource          resource(sl::ResourceType::eTex2d,
                                               color,
                                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                const sl::ResourceTag tag(&resource,
                                          sl::kBufferTypeHUDLessColor,
                                          lifetime,
                                          &outputSize);
                if (check(api->setTagForFrame(*token, viewport, &tag, 1, nullptr),
                          "tag HUDless color"))
                    return true;
            } else if (warnings++ < 12) {
                log.warn("DLSS-G: incompatible HUDless texture, using back buffer");
            }
        }
        const sl::ResourceTag clear(nullptr, sl::kBufferTypeHUDLessColor, lifetime);
        if (!check(api->setTagForFrame(*token, viewport, &clear, 1, nullptr),
                   "clear HUDless color"))
            disable();
        return false;
    }

    void disable() {
        prepared = false;
        if (!enabled || !streamline::api())
            return;
        generation(false);
        if (token) {
            // Drop the last scene's tags on the first frame without a scene.
            constexpr auto        lifetime = sl::ResourceLifecycle::eValidUntilPresent;
            const sl::ResourceTag tags[] {{nullptr, sl::kBufferTypeDepth, lifetime},
                                          {nullptr, sl::kBufferTypeMotionVectors, lifetime},
                                          {nullptr, sl::kBufferTypeHUDLessColor, lifetime}};
            check(streamline::api()->setTagForFrame(*token, viewport, tags, 3, nullptr),
                  "clear inputs");
        }
    }

    void before_present() {
        begin_render();
        if (!prepared)
            disable();
        mark(sl::PCLMarker::eRenderSubmitEnd);
        mark(sl::PCLMarker::ePresentStart);
    }

    void after_present() {
        if (!logger || !streamline::api())
            return;
        mark(sl::PCLMarker::ePresentEnd);
        token     = nullptr;
        rendering = prepared = false;
    }

    void pause() {
        disable();
        // A resize can discard a tagged frame before its Present.
        if (rendering) {
            mark(sl::PCLMarker::eRenderSubmitEnd);
            rendering = false;
            token     = nullptr;
        }
        if (logger && streamline::api())
            check(streamline::api()->freeResources(sl::kFeatureDLSS_G, viewport), "free resources");
    }
} // namespace dlss_fg
