#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"

#include <memory>

namespace hc {

/// "minimise everything", "show the desktop", "switch to Chrome",
/// "go to Spotify", "close Notepad". Closing asks the app nicely (as if its
/// X was clicked), so unsaved work still gets its "save?" prompt.
class WindowSkill final : public ISkill {
public:
    explicit WindowSkill(std::shared_ptr<Desktop> desktop) : desktop_(std::move(desktop)) {}
    std::string_view Name() const override { return "windows"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::shared_ptr<Desktop> desktop_;
};

/// The app named after "switch to"/"close", or nullopt.
std::optional<std::string> ParseAppAfter(std::string_view normalized, std::initializer_list<std::string_view> verbs);

}  // namespace hc
