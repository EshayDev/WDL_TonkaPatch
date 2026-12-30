#pragma once

#include <filesystem>

#include "config/settings.hpp"

namespace startup {
    void run(const std::filesystem::path &path, const config::Settings &settings);
} // namespace startup
