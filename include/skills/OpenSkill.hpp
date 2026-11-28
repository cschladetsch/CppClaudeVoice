#pragma once

#include "Skill.hpp"

namespace hc {

/// Opens allowlisted apps, folders and websites, and runs web searches
/// (the router and launcher are in Actions.hpp).
class OpenSkill final : public ISkill {
public:
    std::string_view Name() const override { return "open"; }
    std::optional<std::string> Handle(std::string_view request) override;
};

}  // namespace hc
