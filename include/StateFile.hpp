#pragma once

#include <filesystem>
#include <string_view>

#include <nlohmann/json.hpp>

namespace hc {

/// A small JSON file that keeps something across restarts (timers, alarms,
/// remembered facts). An empty path keeps nothing: Load gives null and Save
/// does nothing, which is what tests get.
class StateFile {
public:
    StateFile() = default;
    explicit StateFile(std::filesystem::path file) : file_(std::move(file)) {}

    /// The saved value, or null if there is none or it can't be read.
    [[nodiscard]] nlohmann::json Load() const;
    /// Writes atomically (a temporary file, then a rename), creating the
    /// folder. Failures are logged, not thrown: losing a timer beats crashing.
    void Save(const nlohmann::json& value) const;

    [[nodiscard]] bool Enabled() const { return !file_.empty(); }
    [[nodiscard]] const std::filesystem::path& Path() const { return file_; }

private:
    std::filesystem::path file_;
};

/// <config.stateDir>/<name>, or an empty StateFile when there's no state dir.
struct Config;
StateFile StateFileFor(const Config& config, std::string_view name);

}  // namespace hc
