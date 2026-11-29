#pragma once

#include <filesystem>
#include <string_view>

namespace hc {

/// The directory holding the running executable (<repo>/bin).
std::filesystem::path ExecutableDir();

/// Where the settings files live: the repository root, i.e. the parent of
/// bin/ when the executable runs from <repo>/bin, otherwise the executable's
/// own directory.
std::filesystem::path AppRoot();

/// <app root>/<name> (hey-computer.json, actions.json). If that file doesn't
/// exist but an old copy is in the home folder, the home copy is used, with a
/// warning to move it.
std::filesystem::path SettingsFile(std::string_view name);

/// Pure part of SettingsFile, for tests: picks root/name, else home/name if
/// only that exists, else root/name.
std::filesystem::path PickSettingsFile(const std::filesystem::path& root, const std::filesystem::path& home,
                                       std::string_view name);

}  // namespace hc
