#pragma once

#include "Skill.hpp"

#include <memory>
#include <vector>

namespace hc {

/// "help", "what can you do": what this session's skills do, by group.
/// "help with timers", "what can I say about Spotify": example phrases for
/// the skills (or the group) the topic names. A topic no skill covers is left
/// to the LLM ("help me with my essay").
class HelpSkill final : public ISkill {
public:
    /// catalog: the session's enabled skills (BuildSkills fills it in after
    /// making this skill). Null: every registered built-in.
    explicit HelpSkill(std::shared_ptr<const std::vector<SkillListing>> catalog = nullptr);
    std::string_view Name() const override { return "help"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// The spoken overview, for --help-style callers and tests.
    [[nodiscard]] std::string Overview() const;
    /// Spoken examples for a topic ("timers", "music"), or nullopt if no skill covers it.
    [[nodiscard]] std::optional<std::string> AboutTopic(std::string_view topic) const;

private:
    [[nodiscard]] const std::vector<SkillListing>& Catalog() const;

    std::shared_ptr<const std::vector<SkillListing>> catalog_;
};

/// The "quoted phrases" of a skill description, minus open-ended ones ("remind me at 5 pm to ...").
std::vector<std::string> ExamplePhrases(std::string_view description);

}  // namespace hc
