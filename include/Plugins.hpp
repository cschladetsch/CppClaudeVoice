#pragma once

#include "Skill.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace hc {

struct LoadedPlugin {
    std::string name;
    std::string description;
    int priority = 70;
    std::filesystem::path file;
    std::unique_ptr<ISkill> skill;
};

/// <exe dir>/plugins.
std::filesystem::path DefaultPluginDir();

/// Loads one plugin library (see HeyPlugin.h).
std::expected<LoadedPlugin, std::string> LoadPlugin(const std::filesystem::path& file, const Config& config);

/// Loads every .dll / .so / .dylib in dir. Failures are logged and skipped.
std::vector<LoadedPlugin> LoadPlugins(const std::filesystem::path& dir, const Config& config);

}  // namespace hc
