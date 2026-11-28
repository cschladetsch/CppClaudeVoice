#pragma once

#include "Skill.hpp"

namespace hc {

/// "what can you do", "help".
class HelpSkill final : public ISkill {
public:
    std::string_view Name() const override { return "help"; }
    std::optional<std::string> Handle(std::string_view request) override;
};

}  // namespace hc
