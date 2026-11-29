#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"

#include <memory>

namespace hc {

/// Screen settings: "set the brightness to 40", "brighter", "dim the
/// screen", "turn on dark mode", "night light on" (opens its settings:
/// Windows has no API for it), "extend the displays", "second screen only".
class DisplaySkill final : public ISkill {
public:
    explicit DisplaySkill(std::shared_ptr<Desktop> desktop) : desktop_(std::move(desktop)) {}
    std::string_view Name() const override { return "display"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::optional<std::string> Brightness(const std::string& n);
    std::shared_ptr<Desktop> desktop_;
};

}  // namespace hc
