#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"

#include <memory>

namespace hc {

/// "type this: see you at eight", "type hello world", "press enter":
/// types into whichever window has the keyboard focus, with the casing
/// and punctuation the transcript has.
class DictationSkill final : public ISkill {
public:
    explicit DictationSkill(std::shared_ptr<Desktop> desktop) : desktop_(std::move(desktop)) {}
    std::string_view Name() const override { return "dictation"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::shared_ptr<Desktop> desktop_;
};

/// The text to type, from the original request, or nullopt.
std::optional<std::string> ParseDictation(std::string_view request);

}  // namespace hc
