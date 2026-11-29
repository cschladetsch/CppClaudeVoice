#pragma once

#include "Skill.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace hc {

/// Arithmetic and unit conversions, worked out locally (no LLM guessing):
/// "what's 17 times 23", "what is 15 percent of 80", "square root of 2",
/// "2 to the power of 10", "convert 5 miles to kilometres",
/// "how many cups in a litre", "100 fahrenheit in celsius".
class CalcSkill final : public ISkill {
public:
    std::string_view Name() const override { return "calc"; }
    std::optional<std::string> Handle(std::string_view request) override;
};

/// The value of a spoken calculation, or nullopt if the text isn't one.
/// Errors ("divide by zero") come back as the unexpected string.
struct CalcResult {
    bool ok = true;
    double value = 0;
    std::string error;  // set when !ok: what to say instead
};
std::optional<CalcResult> Calculate(std::string_view request);

/// "5 miles is 8.04672 kilometres.", or nullopt if this isn't a conversion.
std::optional<std::string> Convert(std::string_view request);

/// How a number is said: 84, 3.5, 1.41421356, -0.25 (no exponent for
/// everyday sizes, at most `digits` significant digits).
std::string SpokenNumberText(double value, int digits = 10);

}  // namespace hc
