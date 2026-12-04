#pragma once

#include "Memory.hpp"
#include "Skill.hpp"

#include <memory>

namespace hc {

/// "remember that my car is on level 3", "what do you remember", "forget
/// about my car", "forget everything". The facts go to the LLM with every
/// question (Memory), so "where did I park?" is answered from them.
class MemorySkill final : public ISkill {
public:
    explicit MemorySkill(std::shared_ptr<Memory> memory) : memory_(std::move(memory)) {}
    std::string_view Name() const override { return "memory"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::shared_ptr<Memory> memory_;
};

/// "my car is on level 3" -> "your car is on level 3" (for the reply).
std::string SecondPerson(std::string_view text);

}  // namespace hc
