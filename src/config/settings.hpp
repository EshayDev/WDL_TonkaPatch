#pragma once

#include <filesystem>

namespace config {
    enum class Upscaler { Off, DLSS, FSR, XeSS };
    enum class Quality {
        Native,
        Quality,
        Balanced,
        Performance,
        UltraPerformance,
        UltraQuality,
        UltraQualityPlus
    };
    struct Settings {
        bool     logging            = true;
        bool     freeStartupCursor  = true;
        bool     skipIntro          = true;
        bool     skipOnlineWait     = false;
        bool     removeCutsceneBars = true;
        bool     unlockFrameRate    = true;
        Upscaler upscaler           = Upscaler::Off;
        Quality  quality            = Quality::Native;
        Upscaler frameMethod        = Upscaler::Off;

        bool graphics() const { return upscaler != Upscaler::Off || frameMethod != Upscaler::Off; }
    };

    Settings read(const std::filesystem::path &path);
} // namespace config
