#include "config/settings.hpp"

#include <cstring>

#include <mini/ini.h>

config::Settings config::read(const std::filesystem::path &path) {
    mINI::INIStructure ini;
    mINI::INIFile(path).read(ini);
    const auto enabled = [&](const char *section, const char *key, bool fallback) {
        const auto value = ini.get(section).get(key);
        if (value.empty())
            return fallback;
        return !_stricmp(value.c_str(), "true") || !_stricmp(value.c_str(), "yes") || value == "1";
    };
    const auto method = [](const std::string &name) {
        if (!_stricmp(name.c_str(), "DLSS"))
            return Upscaler::DLSS;
        if (!_stricmp(name.c_str(), "FSR"))
            return Upscaler::FSR;
        if (!_stricmp(name.c_str(), "XeSS"))
            return Upscaler::XeSS;
        return Upscaler::Off;
    };
    Settings settings {
        enabled("Logging", "Enabled", true),
        enabled("Free Cursor on Startup", "Enabled", true),
        enabled("Intro Skip", "Enabled", true),
        enabled("Skip Online Wait", "Enabled", enabled("Shorten Online Wait", "Enabled", false)),
        enabled("Remove Cutscene Bars", "Enabled", true),
        enabled("Unlock Menu and Loading FPS", "Enabled", true)};
    const auto upscaling          = ini.get("Upscaling");
    settings.upscaler             = method(upscaling.get("Method"));
    const auto            mode    = upscaling.get("Mode");
    constexpr const char *modes[] = {"Native",
                                     "Quality",
                                     "Balanced",
                                     "Performance",
                                     "Ultra Performance",
                                     "Ultra Quality",
                                     "Ultra Quality Plus"};
    if (!mode.empty()) {
        const unsigned count = settings.upscaler == Upscaler::XeSS ? 7 : 5;
        unsigned       index = 0;
        while (index < count && _stricmp(mode.c_str(), modes[index]))
            ++index;
        if (index == count)
            settings.upscaler = Upscaler::Off;
        else
            settings.quality = static_cast<Quality>(index);
    }
    settings.frameMethod = method(ini.get("Frame Generation").get("Mode"));
    return settings;
}
