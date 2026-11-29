#pragma once

#include "Skill.hpp"

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// One entry of actions.json: spoken phrases mapped to a PowerShell command
/// that the user wrote. See actions.example.json for the format.
struct CustomAction {
    std::vector<std::string> phrases;  // may contain one "{text}" capture
    std::string command;               // PowerShell; captured text is in $env:HEY_TEXT
    std::string say;                   // spoken after launching; "{text}" is substituted
    bool console = false;              // show a PowerShell window that stays open
};

std::expected<std::vector<CustomAction>, std::string> ParseCustomActions(std::string_view json);

/// If request (already normalized) matches phrase, the captured text
/// ("" when the phrase has no "{text}"); otherwise nullopt.
std::optional<std::string> MatchPhrase(std::string_view phrase, std::string_view normalizedRequest);

/// argv that runs a PowerShell command without a shell in between.
std::vector<std::string> PowerShellCommand(std::string_view command, bool console);

/// actions.json in the repository root (see SettingsFile in Paths.hpp).
std::filesystem::path DefaultActionsFile();

/// Runs the user's own commands. They are arbitrary by design, which is why
/// they live in a file only the user edits; spoken words never become part
/// of the command line, only of $env:HEY_TEXT. The file is re-read when it
/// changes, so edits apply without a restart.
class CustomActionSkill final : public ISkill {
public:
    explicit CustomActionSkill(std::filesystem::path file) : file_(std::move(file)) { Reload(); }
    std::string_view Name() const override { return "custom"; }
    std::optional<std::string> Handle(std::string_view request) override;
    [[nodiscard]] std::size_t Count() const { return actions_.size(); }

private:
    void Reload();

    std::filesystem::path file_;
    std::filesystem::file_time_type loadedAt_{};
    std::vector<CustomAction> actions_;
};

}  // namespace hc
