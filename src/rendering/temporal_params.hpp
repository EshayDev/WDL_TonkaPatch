#pragma once
#include <nvsdk_ngx_params.h>

#include <Windows.h>

namespace temporal_params {
    bool              install(HMODULE engine);
    bool              local(const NVSDK_NGX_Parameter *params);
    NVSDK_NGX_Handle *handle();
} // namespace temporal_params
