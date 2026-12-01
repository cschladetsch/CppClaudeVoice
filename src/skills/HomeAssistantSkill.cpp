#include "skills/HomeAssistantSkill.hpp"

#include "Config.hpp"
#include "SpokenText.hpp"
#include "Utterance.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <ranges>

namespace hc {
namespace {

using nlohmann::json;

HC_REGISTER_SKILL({.name = "home",
                   .description = "Home Assistant: \"turn on the kitchen light\", \"dim the lamp\", \"is the porch light on\"",
                   .summary = "control your lights and switches with Home Assistant",
                   .group = "Smart home",
                   .priority = 49,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<HomeAssistantSkill>(Setting(c.config, "home-assistant.url"),
                                                                   Setting(c.config, "home-assistant.token"), c.web);
                   }});

bool LightWords(std::string_view n) {
    if (HasPhrase(n, "night light") || HasPhrase(n, "light mode") || HasPhrase(n, "light theme")) return false;
    return AnyWord(n, {"light", "lights", "lamp", "lamps", "plug", "plugs", "bulb", "bulbs", "fan", "heater",
                       "aircon", "air conditioner", "kettle"});
}

/// "Kitchen Lights" -> {"kitchen", "light"}: lower case, plurals folded, filler dropped.
std::vector<std::string> NameWords(std::string_view text) {
    std::vector<std::string> out;
    for (auto& w : SplitWords(NormalizeText(text))) {
        if (OneOf(w, {"the", "my", "all", "a", "an", "of", "in", "on", "please", "every", "both", "room", "s"})) continue;
        if (w.size() > 3 && w.ends_with('s') && !w.ends_with("ss")) w.pop_back();  // lights, lamps, plugs, fans
        out.push_back(std::move(w));
    }
    return out;
}

bool Contains(const std::vector<std::string>& hay, const std::vector<std::string>& needles) {
    return std::ranges::all_of(needles, [&](const std::string& n) { return std::ranges::contains(hay, n); });
}

bool PluralTarget(std::string_view spoken) {
    for (const auto& w : SplitWords(NormalizeText(spoken))) {
        if (OneOf(w, {"lights", "lamps", "plugs", "fans", "switches", "bulbs", "all", "everything"})) return true;
    }
    return false;
}

std::string Spoken(const std::vector<HaEntity>& e) {
    if (e.size() == 1) return e.front().name;
    if (e.size() == 2) return e[0].name + " and " + e[1].name;
    return std::format("{} {}", e.size(), e.front().Domain() == "light" ? "lights" : "devices");
}

}  // namespace

std::optional<HaCommand> ParseHaCommand(std::string_view request) {
    std::string n = NormalizeRequest(request);
    while (!n.empty() && (n.back() == '?' || n.back() == '.')) n.pop_back();
    HaCommand c;
    auto finish = [&](std::string target) -> std::optional<HaCommand> {
        StripPrefix(target, "the ");
        if (target.empty()) return std::nullopt;
        c.target = std::move(target);
        return c;
    };
    // turn on X / turn X on / switch off X ...
    for (std::string_view verb : {"turn ", "switch "}) {
        std::string t = n;
        if (!StripPrefix(t, verb)) continue;
        if (StripPrefix(t, "on ")) return c.kind = HaCommand::Kind::On, finish(t);
        if (StripPrefix(t, "off ")) return c.kind = HaCommand::Kind::Off, finish(t);
        if (StripSuffix(t, " on")) return c.kind = HaCommand::Kind::On, finish(t);
        if (StripSuffix(t, " off")) return c.kind = HaCommand::Kind::Off, finish(t);
        if (StripSuffix(t, " back on")) return c.kind = HaCommand::Kind::On, finish(t);
    }
    if (std::string t = n; StripPrefix(t, "toggle ")) return c.kind = HaCommand::Kind::Toggle, finish(t);
    for (std::string_view verb : {"activate ", "run the scene ", "set the scene ", "start the scene "}) {
        if (std::string t = n; StripPrefix(t, verb)) {
            StripSuffix(t, " scene");
            return c.kind = HaCommand::Kind::Activate, finish(t);
        }
    }
    // dim / brighten / set X to N percent
    const auto w = SplitWords(n);
    std::optional<int> percent;
    std::size_t numberAt = std::string::npos;
    for (std::size_t i = 0; i < w.size(); ++i) {
        std::string word = w[i];
        const bool pctSign = word.ends_with('%');
        if (pctSign) word.pop_back();
        std::vector<std::string> one{word};
        auto num = ParseNumberAt(pctSign ? one : w, pctSign ? 0 : i);
        if (!num || w[i] == "a" || w[i] == "an") continue;
        const std::size_t next = pctSign ? i + 1 : num->next;
        if (pctSign || (next < w.size() && OneOf(w[next], {"percent", "per", "%"}))) {
            percent = static_cast<int>(std::lround(num->value));
            numberAt = i;
            break;
        }
    }
    const bool dim = n.starts_with("dim ");
    const bool brighten = n.starts_with("brighten ");
    if (dim || brighten || (n.starts_with("set ") && percent)) {
        std::string t = n.substr(n.find(' ') + 1);
        if (numberAt != std::string::npos) {
            // Cut " to 30 percent" / " at 30%" off the target.
            std::string head;
            for (std::size_t i = 0; i < numberAt; ++i) head += (head.empty() ? "" : " ") + w[i];
            t = head.substr(head.find(' ') == std::string::npos ? head.size() : head.find(' ') + 1);
            for (std::string_view tail : {" to", " at", " brightness to", " brightness at", " brightness"}) {
                if (StripSuffix(t, tail)) break;
            }
        }
        c.kind = HaCommand::Kind::Brightness;
        c.percent = percent;
        if (!percent) c.step = dim ? -30 : 30;
        StripSuffix(t, " a bit");
        StripSuffix(t, " brightness");
        if (percent && (*percent < 0 || *percent > 100)) return std::nullopt;
        return finish(t);
    }
    // is the porch light on / what's the bedroom temperature / what's the temperature in the bedroom
    for (std::string_view lead : {"is the ", "is my ", "are the ", "are my "}) {
        std::string t = n;
        if (!StripPrefix(t, lead)) continue;
        for (std::string_view tail : {" on", " off", " open", " closed", " running"}) {
            if (StripSuffix(t, tail)) return c.kind = HaCommand::Kind::Query, finish(t);
        }
    }
    for (std::string_view lead : {"what's the ", "what is the ", "how warm is the ", "how cold is the ",
                                  "how hot is the ", "how humid is the "}) {
        std::string t = n;
        if (!StripPrefix(t, lead)) continue;
        c.kind = HaCommand::Kind::Query;
        if (lead.find("warm") != std::string_view::npos || lead.find("cold") != std::string_view::npos ||
            lead.find("hot") != std::string_view::npos) {
            c.attribute = "temperature";
        } else if (lead.find("humid") != std::string_view::npos) {
            c.attribute = "humidity";
        }
        for (std::string_view a : {"temperature", "humidity"}) {
            std::string x = t;
            if (StripPrefix(x, std::string{a} + " in the ") || StripPrefix(x, std::string{a} + " in ") ||
                StripSuffix(x, " " + std::string{a})) {
                c.attribute = a;
                t = x;
                break;
            }
        }
        return finish(t);
    }
    return std::nullopt;
}

std::vector<HaEntity> MatchEntities(const std::vector<HaEntity>& all, std::string_view spoken,
                                    const std::vector<std::string>& domains, bool loose) {
    std::vector<const HaEntity*> pool;
    for (const auto& e : all) {
        if (domains.empty() || std::ranges::contains(domains, e.Domain())) pool.push_back(&e);
    }
    const auto want = NameWords(spoken);
    const bool plural = PluralTarget(spoken);
    auto collect = [](const std::vector<const HaEntity*>& v) {
        std::vector<HaEntity> out;
        for (const auto* e : v) out.push_back(*e);
        return out;
    };
    // "the lights" / "all the lights": every light.
    if (loose && (want == std::vector<std::string>{"light"} || want.empty())) {
        std::vector<const HaEntity*> lights;
        for (const auto* e : pool) {
            if (e->Domain() == "light") lights.push_back(e);
        }
        return collect(lights);
    }
    std::vector<const HaEntity*> exact, holding;
    for (const auto* e : pool) {
        const auto name = NameWords(e->name);
        if (name == want) exact.push_back(e);
        else if (!want.empty() && Contains(name, want)) holding.push_back(e);
    }
    if (!exact.empty() && !plural) return collect({exact.front()});
    if (!exact.empty() || !holding.empty()) {
        std::vector<const HaEntity*> both = exact;
        both.insert(both.end(), holding.begin(), holding.end());
        if (plural) {
            // "the kitchen lights" means the lights, not the kitchen's other switches, if it has lights.
            if (std::ranges::contains(want, std::string{"light"})) {
                std::vector<const HaEntity*> lights;
                for (const auto* e : both) {
                    if (e->Domain() == "light") lights.push_back(e);
                }
                if (!lights.empty()) return collect(lights);
            }
            return collect(both);
        }
        std::ranges::sort(both, {}, [](const HaEntity* e) { return e->name.size(); });
        return collect({both.front()});
    }
    if (!loose) return {};
    // "the lamp in the lounge" for "Lounge Lamp": the name's words are all in what was said.
    const HaEntity* best = nullptr;
    std::size_t bestWords = 0;
    for (const auto* e : pool) {
        const auto name = NameWords(e->name);
        if (!name.empty() && Contains(want, name) && name.size() > bestWords) {
            best = e;
            bestWords = name.size();
        }
    }
    if (best) return collect({best});
    return {};
}

HomeAssistantSkill::HomeAssistantSkill(std::string url, std::string token, WebFn web)
    : url_(std::move(url)), token_(std::move(token)), web_(std::move(web)) {
    while (url_.ends_with('/')) url_.pop_back();
}

std::vector<HaEntity> HomeAssistantSkill::ParseStates(std::string_view text) {
    std::vector<HaEntity> out;
    const auto j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_array()) return out;
    for (const auto& s : j) {
        if (!s.is_object() || !s.contains("entity_id")) continue;
        HaEntity e;
        e.id = s.value("entity_id", std::string{});
        e.state = s.value("state", std::string{});
        const auto attrs = s.value("attributes", json::object());
        e.name = attrs.value("friendly_name", e.id.substr(e.id.find('.') + 1));
        e.unit = attrs.value("unit_of_measurement", std::string{});
        if (e.Domain() == "climate" && attrs.contains("current_temperature") && attrs["current_temperature"].is_number()) {
            e.state = std::format("{}", attrs["current_temperature"].get<double>());
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::expected<std::vector<HaEntity>, std::string> HomeAssistantSkill::States() {
    if (!cache_.empty() && std::chrono::steady_clock::now() - cachedAt_ < std::chrono::seconds{10}) return cache_;
    auto r = web_(WebRequest{.method = "GET", .url = url_ + "/api/states",
                             .headers = {{"Authorization", "Bearer " + token_}}, .body = {}});
    if (!r) return std::unexpected(r.error());
    if (r->status == 401) return std::unexpected("Home Assistant rejected the token");
    if (r->status != 200) return std::unexpected(std::format("Home Assistant answered HTTP {}", r->status));
    cache_ = ParseStates(r->body);
    cachedAt_ = std::chrono::steady_clock::now();
    return cache_;
}

std::expected<void, std::string> HomeAssistantSkill::Call(const std::string& domain, const std::string& service,
                                                          const std::vector<std::string>& ids,
                                                          std::optional<int> brightnessPct, int brightnessStep) {
    json body{{"entity_id", ids}};
    if (brightnessPct) body["brightness_pct"] = *brightnessPct;
    if (brightnessStep) body["brightness_step_pct"] = brightnessStep;
    auto r = web_(WebRequest{.method = "POST",
                             .url = std::format("{}/api/services/{}/{}", url_, domain, service),
                             .headers = {{"Authorization", "Bearer " + token_}, {"Content-Type", "application/json"}},
                             .body = body.dump()});
    if (!r) return std::unexpected(r.error());
    if (r->status >= 400) return std::unexpected(std::format("HTTP {}: {}", r->status, r->body.substr(0, 200)));
    cache_.clear();  // states have changed
    return {};
}

std::optional<std::string> HomeAssistantSkill::Handle(std::string_view request) {
    const auto cmd = ParseHaCommand(request);
    if (!cmd) return std::nullopt;
    const std::string n = NormalizeRequest(request);
    const bool lighty = LightWords(n);
    if (url_.empty() || token_.empty()) {
        if (!lighty || cmd->kind == HaCommand::Kind::Query) return std::nullopt;
        return "Home Assistant isn't set up yet. Add its address and a long-lived access token under home-assistant "
               "in hey-computer.json.";
    }
    auto states = States();
    if (!states) {
        spdlog::warn("home assistant: {}", states.error());
        return lighty ? std::optional<std::string>{"Sorry, I couldn't reach Home Assistant."} : std::nullopt;
    }
    using Kind = HaCommand::Kind;
    std::vector<std::string> domains;
    switch (cmd->kind) {
        case Kind::On: domains = {"light", "switch", "fan", "input_boolean", "scene", "script", "climate", "media_player"}; break;
        case Kind::Off:
        case Kind::Toggle: domains = {"light", "switch", "fan", "input_boolean", "climate", "media_player"}; break;
        case Kind::Brightness: domains = {"light"}; break;
        case Kind::Activate: domains = {"scene", "script"}; break;
        case Kind::Query: domains = {}; break;
    }
    auto matches = MatchEntities(*states, cmd->target, domains, cmd->kind != Kind::Query);
    if (cmd->kind == Kind::Query) {
        if (!cmd->attribute.empty()) {
            // "the bedroom temperature": a sensor whose name or unit says temperature.
            std::vector<HaEntity> sensors;
            for (const auto& e : *states) {
                const bool isTemp = e.unit == "°C" || e.unit == "°F" || e.Domain() == "climate";
                const bool isHumid = e.unit == "%" && Lowered(e.name).find("humid") != std::string::npos;
                if ((cmd->attribute == "temperature" && isTemp) || (cmd->attribute == "humidity" && isHumid)) {
                    sensors.push_back(e);
                }
            }
            matches = MatchEntities(sensors, cmd->target, {}, true);
            if (matches.empty()) return std::nullopt;  // the weather skill may know (it's after us)
        }
        if (matches.empty()) return std::nullopt;
        const auto& e = matches.front();
        if (e.state == "unavailable" || e.state == "unknown") return std::format("{} isn't reporting right now.", e.name);
        if (!e.unit.empty()) {
            std::string unit = e.unit == "°C" ? " degrees" : e.unit == "°F" ? " degrees" : e.unit == "%" ? " percent" : " " + e.unit;
            std::string v = e.state;
            if (double d = 0; std::from_chars(v.data(), v.data() + v.size(), d).ec == std::errc{}) {
                v = std::format("{}", std::round(d * 10) / 10);
            }
            return std::format("{} is {}{}.", e.name, v, unit);
        }
        return std::format("{} is {}.", e.name, e.state);
    }
    if (matches.empty()) {
        if (!lighty) return std::nullopt;
        return std::format("I couldn't find {} in Home Assistant.", cmd->target);
    }

    // One call per domain ("turn off everything" may mix lights and switches).
    std::vector<std::string> doneDomains;
    for (const auto& e : matches) {
        const std::string d = e.Domain();
        if (std::ranges::contains(doneDomains, d)) continue;
        doneDomains.push_back(d);
        std::vector<std::string> ids;
        for (const auto& m : matches) {
            if (m.Domain() == d) ids.push_back(m.id);
        }
        std::string service;
        switch (cmd->kind) {
            case Kind::On: service = d == "scene" || d == "script" ? "turn_on" : "turn_on"; break;
            case Kind::Off: service = "turn_off"; break;
            case Kind::Toggle: service = "toggle"; break;
            case Kind::Brightness: service = "turn_on"; break;
            case Kind::Activate: service = "turn_on"; break;
            case Kind::Query: break;
        }
        if (auto ok = Call(d, service, ids, cmd->kind == Kind::Brightness ? cmd->percent : std::nullopt,
                           cmd->kind == Kind::Brightness ? cmd->step : 0);
            !ok) {
            spdlog::warn("home assistant {}.{}: {}", d, service, ok.error());
            return std::format("Sorry, Home Assistant couldn't do that: {}.", ok.error());
        }
    }
    const std::string what = Spoken(matches);
    switch (cmd->kind) {
        case Kind::On:
            if (matches.front().Domain() == "scene" || matches.front().Domain() == "script") return std::format("{} is on.", what);
            return std::format("Turned on {}.", what);
        case Kind::Off: return std::format("Turned off {}.", what);
        case Kind::Toggle: return std::format("Toggled {}.", what);
        case Kind::Brightness:
            if (cmd->percent) return std::format("{} set to {} percent.", what, *cmd->percent);
            return std::format("{} {}.", cmd->step < 0 ? "Dimmed" : "Brightened", what);
        case Kind::Activate: return std::format("{} activated.", what);
        case Kind::Query: break;
    }
    return std::nullopt;
}

}  // namespace hc
