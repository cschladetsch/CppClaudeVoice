#pragma once

#include "Skill.hpp"

namespace hc {

/// "what time is it", "what's the date", "what day is it".
class ClockSkill final : public ISkill {
public:
    explicit ClockSkill(ClockSource clock) : clock_(std::move(clock)) {}
    std::string_view Name() const override { return "clock"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    ClockSource clock_;
};

}  // namespace hc
