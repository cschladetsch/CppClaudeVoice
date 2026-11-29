#pragma once

#include "Skill.hpp"

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

struct HaEntity {
    std::string id;    // "light.kitchen"
    std::string name;  // "Kitchen Light"
    std::string state; // "on", "21.5"
    std::string unit;  // "°C"
    [[nodiscard]] std::string Domain() const { return id.substr(0, id.find('.')); }
};

struct HaCommand {
    enum class Kind { On, Off, Toggle, Brightness, Activate, Query };
    Kind kind = Kind::On;
    std::string target;           // "the kitchen lights"
    std::optional<int> percent;   // Brightness
    int step = 0;                 // Brightness: +/- when no percent ("brighten", "dim")
    std::string attribute;        // Query: "temperature", "humidity", "" = state
};
std::optional<HaCommand> ParseHaCommand(std::string_view request);

/// Entities matching a spoken name: exact name first, then names holding
/// all its words ("kitchen lights" -> every kitchen light), then "the
/// lights" -> all lights, and with loose a name whose words were all said
/// ("the lamp in the lounge" -> Lounge Lamp). domains limits which kinds count.
std::vector<HaEntity> MatchEntities(const std::vector<HaEntity>& all, std::string_view spoken,
                                    const std::vector<std::string>& domains, bool loose = true);

/// Home Assistant: "turn on the kitchen light", "turn off all the lights",
/// "dim the lounge lamp to 30 percent", "activate movie night", "is the
/// porch light on", "what's the bedroom temperature". Needs home-assistant
/// url and a long-lived access token in hey-computer.json.
class HomeAssistantSkill final : public ISkill {
public:
    HomeAssistantSkill(std::string url, std::string token, WebFn web);
    std::string_view Name() const override { return "home"; }
    std::optional<std::string> Handle(std::string_view request) override;

    static std::vector<HaEntity> ParseStates(std::string_view json);

private:
    std::expected<std::vector<HaEntity>, std::string> States();
    std::expected<void, std::string> Call(const std::string& domain, const std::string& service,
                                          const std::vector<std::string>& ids, std::optional<int> brightnessPct,
                                          int brightnessStep);
    std::string url_;
    std::string token_;
    WebFn web_;
    std::vector<HaEntity> cache_;
    std::chrono::steady_clock::time_point cachedAt_{};
};

}  // namespace hc
