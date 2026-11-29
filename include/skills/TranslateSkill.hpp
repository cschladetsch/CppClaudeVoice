#pragma once

#include "Skill.hpp"
#include "skills/Background.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace hc {

struct TranslateRequest {
    std::string text;      // "thank you very much"
    std::string language;  // "Japanese"
    std::string code;      // "ja"
};

/// "how do you say thank you in Japanese", "translate where is the station
/// into French", "what's goodbye in Spanish". nullopt if it isn't one, or
/// the language isn't one we know.
std::optional<TranslateRequest> ParseTranslateRequest(std::string_view request);

/// The local model translates; the answer is spoken in a voice for that
/// language when there is one (see "voices" in hey-computer.json), and
/// otherwise sounded out in the usual voice.
class TranslateSkill final : public ISkill {
public:
    explicit TranslateSkill(AskFn ask) : ask_(std::move(ask)) {}
    std::string_view Name() const override { return "translate"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// The model's two-line answer -> what to say (exposed for tests).
    static std::optional<std::string> Reply(const TranslateRequest& r, std::string_view answer);

private:
    AskFn ask_;
};

}  // namespace hc
