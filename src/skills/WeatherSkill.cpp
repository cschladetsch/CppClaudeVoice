#include "skills/WeatherSkill.hpp"

#include "Actions.hpp"
#include "Utterance.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>

namespace hc {
namespace {

using nlohmann::json;

constexpr std::array<std::string_view, 7> kWeekdayNames{"sunday",   "monday", "tuesday", "wednesday",
                                                        "thursday", "friday", "saturday"};
constexpr std::array<std::string_view, 7> kWeekdaySpoken{"Sunday",   "Monday", "Tuesday", "Wednesday",
                                                         "Thursday", "Friday", "Saturday"};

HC_REGISTER_SKILL({.name = "weather",
                   .description = "Open-Meteo forecasts: \"what's the weather\", \"will it rain in Paris tomorrow\"",
                   .summary = "give you the weather forecast",
                   .group = "Everyday",
                   .priority = 50,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<WeatherSkill>(
                           c.fetch, WeatherOptions{.location = c.config.location, .units = c.config.units});
                   }});

/// Removes every word-boundary occurrence of phrase from s.
void ErasePhrase(std::string& s, std::string_view phrase) {
    for (std::size_t pos = 0; (pos = s.find(phrase, pos)) != std::string::npos;) {
        const bool startOk = pos == 0 || s[pos - 1] == ' ';
        const std::size_t end = pos + phrase.size();
        const bool endOk = end == s.size() || s[end] == ' ';
        if (startOk && endOk) s.replace(pos, phrase.size(), " ");
        else ++pos;
    }
}

std::string CollapseSpaces(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out.push_back(c);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool IsRainCode(int c) { return (c >= 51 && c <= 67) || (c >= 80 && c <= 82) || c >= 95; }
bool IsSnowCode(int c) { return (c >= 71 && c <= 77) || c == 85 || c == 86; }

std::optional<double> Number(const json& j, std::string_view key) {
    const auto it = j.find(key);
    if (it == j.end()) return std::nullopt;
    if (it->is_number()) return it->get<double>();
    if (it->is_string()) {  // geojs.io sends coordinates as strings
        const auto& s = it->get_ref<const std::string&>();
        double v = 0;
        auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (ec == std::errc{} && p == s.data() + s.size()) return v;
    }
    return std::nullopt;
}

std::optional<double> NumberAt(const json& j, std::string_view key, std::size_t i) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_array() || i >= it->size() || !(*it)[i].is_number()) return std::nullopt;
    return (*it)[i].get<double>();
}

std::string String(const json& j, std::string_view key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

long Round(double v) { return std::lround(v); }

/// "a 30 percent" / "an 80 percent".
std::string Percent(long p) {
    const bool an = p == 8 || p == 11 || p == 18 || (p >= 80 && p <= 89);
    return std::format("{} {} percent", an ? "an" : "a", p);
}

std::optional<unsigned> WeekdayOf(const std::string& isoDate) {
    int y = 0;
    unsigned m = 0, d = 0;
    if (isoDate.size() != 10) return std::nullopt;
    std::from_chars(isoDate.data(), isoDate.data() + 4, y);
    std::from_chars(isoDate.data() + 5, isoDate.data() + 7, m);
    std::from_chars(isoDate.data() + 8, isoDate.data() + 10, d);
    const std::chrono::year_month_day ymd{std::chrono::year{y}, std::chrono::month{m}, std::chrono::day{d}};
    if (!ymd.ok()) return std::nullopt;
    return std::chrono::weekday{std::chrono::sys_days{ymd}}.c_encoding();
}

bool UsesImperial(Units units, std::string_view countryCode) {
    if (units != Units::Auto) return units == Units::Imperial;
    return countryCode == "US" || countryCode == "LR" || countryCode == "MM";
}

}  // namespace

std::string_view DescribeWeatherCode(int code) {
    switch (code) {
        case 0: return "clear skies";
        case 1: return "mostly clear skies";
        case 2: return "partly cloudy skies";
        case 3: return "overcast skies";
        case 45:
        case 48: return "fog";
        case 51: return "light drizzle";
        case 53: return "drizzle";
        case 55: return "heavy drizzle";
        case 56:
        case 57: return "freezing drizzle";
        case 61: return "light rain";
        case 63: return "rain";
        case 65: return "heavy rain";
        case 66:
        case 67: return "freezing rain";
        case 71: return "light snow";
        case 73: return "snow";
        case 75: return "heavy snow";
        case 77: return "snow grains";
        case 80: return "light showers";
        case 81: return "showers";
        case 82: return "heavy showers";
        case 85: return "light snow showers";
        case 86: return "snow showers";
        case 95: return "thunderstorms";
        case 96:
        case 99: return "thunderstorms with hail";
        default: return "mixed weather";
    }
}

std::optional<Place> ParseLatLon(std::string_view text) {
    const auto comma = text.find(',');
    if (comma == std::string_view::npos) return std::nullopt;
    auto parse = [](std::string_view s) -> std::optional<double> {
        while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
        while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
        double v = 0;
        auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (s.empty() || ec != std::errc{} || p != s.data() + s.size()) return std::nullopt;
        return v;
    };
    const auto lat = parse(text.substr(0, comma));
    const auto lon = parse(text.substr(comma + 1));
    if (!lat || !lon || std::abs(*lat) > 90 || std::abs(*lon) > 180) return std::nullopt;
    return Place{.name = "your area", .latitude = *lat, .longitude = *lon, .countryCode = {}};
}

std::optional<WeatherQuery> ParseWeatherQuery(std::string_view request) {
    std::string n = NormalizeRequest(request);
    if (n.starts_with("why ") || n.starts_with("explain ") || n.starts_with("how does ") ||
        AnyPhrase(n, {"climate", "weather channel", "weather app"})) {
        return std::nullopt;
    }

    WeatherQuery q;
    if (AnyPhrase(n, {"will it rain", "is it going to rain", "is it raining", "going to rain", "chance of rain",
                      "need an umbrella", "need a raincoat", "will it be raining", "rain today", "rain tomorrow"})) {
        q.ask = WeatherQuery::Ask::Rain;
    } else if (AnyPhrase(n, {"will it snow", "is it going to snow", "is it snowing", "going to snow",
                             "chance of snow"})) {
        q.ask = WeatherQuery::Ask::Snow;
    } else if (!HasWord(n, "of") &&
               AnyPhrase(n, {"how hot is it", "how cold is it", "how warm is it", "how hot will it",
                             "how cold will it", "how warm will it", "temperature outside", "temperature today",
                             "temperature tomorrow", "what's the temperature", "what is the temperature",
                             "is it hot", "is it cold", "is it warm"})) {
        q.ask = WeatherQuery::Ask::Temperature;
    } else if (!AnyPhrase(n, {"weather", "forecast"})) {
        return std::nullopt;
    }

    if (HasPhrase(n, "tomorrow")) {
        q.current = false;
        q.dayOffset = 1;
    } else if (AnyPhrase(n, {"this weekend", "the weekend", "weekend"})) {
        q.current = false;
        q.weekday = 6;
    } else {
        for (unsigned d = 0; d < kWeekdayNames.size(); ++d) {
            if (HasWord(n, kWeekdayNames[d])) {
                q.current = false;
                q.weekday = d;
            }
        }
        if (!q.weekday && AnyPhrase(n, {"today", "tonight", "this afternoon", "this evening", "later"})) {
            q.current = false;
            q.dayOffset = 0;
        }
        if (HasPhrase(n, "is it raining") || HasPhrase(n, "is it snowing")) q.current = true;
    }

    // Place: whatever follows the last " in " / " for " once time words are gone.
    for (std::string_view p : {"this weekend", "the weekend", "weekend", "this week", "the week", "next week",
                               "the next few days", "this morning", "this afternoon", "this evening", "tonight",
                               "tomorrow", "today", "right now", "now", "later", "outside", "like", "going to be",
                               "on"}) {
        ErasePhrase(n, p);
    }
    for (auto d : kWeekdayNames) ErasePhrase(n, d);
    n = " " + CollapseSpaces(n);
    std::size_t cut = std::string::npos;
    for (std::string_view prep : {" in ", " for ", " at "}) {
        if (auto pos = n.rfind(prep); pos != std::string::npos && (cut == std::string::npos || pos > cut)) {
            cut = pos + prep.size();
        }
    }
    if (cut != std::string::npos && cut < n.size()) {
        std::string place = CollapseSpaces(n.substr(cut));
        static constexpr std::array<std::string_view, 10> kHere{"here",    "my area",    "my city",  "my location",
                                                                "my town", "the area",   "the city", "this area",
                                                                "the",     "my place"};
        if (!std::ranges::contains(kHere, std::string_view{place}) && !place.empty()) q.place = place;
    }
    return q;
}

std::expected<Place, std::string> WeatherSkill::Geocode(std::string_view name) {
    std::string tryName{name};
    while (!tryName.empty()) {
        const auto body = fetch_(std::format("https://geocoding-api.open-meteo.com/v1/search?name={}&count=1&language=en&format=json",
                                             UrlEncode(tryName)));
        if (!body) return std::unexpected(body.error());
        const json j = json::parse(*body, nullptr, false);
        if (j.is_discarded()) return std::unexpected("geocoding: bad JSON");
        if (auto r = j.find("results"); r != j.end() && r->is_array() && !r->empty()) {
            const json& first = r->front();
            const auto lat = Number(first, "latitude"), lon = Number(first, "longitude");
            if (lat && lon) {
                return Place{.name = String(first, "name"), .latitude = *lat, .longitude = *lon,
                             .countryCode = String(first, "country_code")};
            }
        }
        // "paris france" -> "paris": the API matches place names only.
        const auto space = tryName.rfind(' ');
        if (space == std::string::npos) break;
        tryName.erase(space);
    }
    return std::unexpected(std::format("no place called '{}'", name));
}

std::expected<Place, std::string> WeatherSkill::Home() {
    if (home_) return *home_;
    if (!options_.location.empty()) {
        if (auto ll = ParseLatLon(options_.location)) return *(home_ = *ll);
        auto place = Geocode(options_.location);
        if (place) home_ = *place;
        return place;
    }
    std::string lastError = "no location service answered";
    for (std::string_view url : {"https://get.geojs.io/v1/ip/geo.json", "https://ipwho.is/"}) {
        const auto body = fetch_(std::string{url});
        if (!body) {
            lastError = body.error();
            continue;
        }
        const json j = json::parse(*body, nullptr, false);
        if (j.is_discarded()) continue;
        if (auto ok = j.find("success"); ok != j.end() && ok->is_boolean() && !ok->get<bool>()) continue;
        const auto lat = Number(j, "latitude"), lon = Number(j, "longitude");
        if (!lat || !lon) continue;
        std::string city = String(j, "city");
        home_ = Place{.name = city.empty() ? "your area" : city, .latitude = *lat, .longitude = *lon,
                      .countryCode = String(j, "country_code")};
        spdlog::info("weather: location {} ({:.3f}, {:.3f}) from IP; use --location to override", home_->name, *lat, *lon);
        return *home_;
    }
    return std::unexpected(lastError);
}

std::expected<std::string, std::string> WeatherSkill::Report(const WeatherQuery& q) {
    std::expected<Place, std::string> place = q.place.empty() ? Home() : Geocode(q.place);
    if (!place) {
        if (!q.place.empty()) return std::format("Sorry, I couldn't find a place called {}.", q.place);
        spdlog::warn("weather: {}", place.error());
        return "Sorry, I couldn't work out where you are. Start me with --location and your city.";
    }
    const bool imperial = UsesImperial(options_.units, place->countryCode);
    std::string url = std::format(
        "https://api.open-meteo.com/v1/forecast?latitude={:.4f}&longitude={:.4f}"
        "&current=temperature_2m,apparent_temperature,weather_code,wind_speed_10m"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
        "&timezone=auto&forecast_days=7",
        place->latitude, place->longitude);
    if (imperial) url += "&temperature_unit=fahrenheit&wind_speed_unit=mph";
    const auto body = fetch_(url);
    if (!body) return std::unexpected(body.error());
    const json j = json::parse(*body, nullptr, false);
    if (j.is_discarded() || !j.contains("daily")) return std::unexpected("forecast: unexpected response");
    const json& daily = j["daily"];
    const json current = j.value("current", json::object());

    // Which day?
    std::size_t day = q.current ? 0 : static_cast<std::size_t>(q.dayOffset);
    std::string when = q.current || q.dayOffset == 0 ? "Today" : "Tomorrow";
    if (q.weekday && daily.contains("time") && daily["time"].is_array()) {
        for (std::size_t i = 0; i < daily["time"].size(); ++i) {
            if (daily["time"][i].is_string() && WeekdayOf(daily["time"][i].get<std::string>()) == *q.weekday) {
                day = i;
                when = i == 0 ? "Today" : i == 1 ? "Tomorrow" : std::format("On {}", kWeekdaySpoken[*q.weekday]);
                break;
            }
        }
    }
    const auto hi = NumberAt(daily, "temperature_2m_max", day);
    const auto lo = NumberAt(daily, "temperature_2m_min", day);
    const auto code = NumberAt(daily, "weather_code", day);
    const auto rain = NumberAt(daily, "precipitation_probability_max", day);
    if (!hi || !lo || !code) return std::unexpected("forecast: missing daily values");
    const int dayCode = static_cast<int>(*code);
    const std::string_view windUnit = imperial ? "miles per hour" : "kilometres per hour";

    const std::string range = std::format("a high of {} and a low of {}", Round(*hi), Round(*lo));
    const std::string chance = rain && Round(*rain) >= 20 ? std::format(", and {} chance of rain", Percent(Round(*rain))) : "";
    const std::string daySentence =
        std::format("{} in {}, expect {}, with {}{}.", when, place->name, DescribeWeatherCode(dayCode), range, chance);

    const auto temp = Number(current, "temperature_2m");
    const auto feels = Number(current, "apparent_temperature");
    const auto nowCode = Number(current, "weather_code");
    const auto wind = Number(current, "wind_speed_10m");
    const bool haveNow = q.current && temp && nowCode;

    switch (q.ask) {
        case WeatherQuery::Ask::Rain:
        case WeatherQuery::Ask::Snow: {
            const bool snow = q.ask == WeatherQuery::Ask::Snow;
            auto wet = [&](int c) { return snow ? IsSnowCode(c) : IsRainCode(c); };
            const std::string_view what = snow ? "snow" : "rain";
            if (haveNow && wet(static_cast<int>(*nowCode))) {
                return std::format("Yes, there's {} in {} right now.", DescribeWeatherCode(static_cast<int>(*nowCode)), place->name);
            }
            const long p = rain ? Round(*rain) : 0;
            std::string verdict;
            if (wet(dayCode) || (!snow && p >= 60)) verdict = std::format("Yes, {} looks likely.", what);
            else if (snow || p < 25) verdict = std::format("Probably not.");
            else verdict = std::format("Possibly.");
            return std::format("{} {}", verdict, daySentence);
        }
        case WeatherQuery::Ask::Temperature:
            if (haveNow) {
                std::string out = std::format("It's {} degrees in {} right now", Round(*temp), place->name);
                if (feels && std::abs(*feels - *temp) >= 3) out += std::format(", but it feels like {}", Round(*feels));
                return out + std::format(". Today has {}.", range);
            }
            return std::format("{} in {}, {}.", when, place->name, range);
        case WeatherQuery::Ask::General:
            break;
    }

    if (!haveNow) return daySentence;
    std::string out = std::format("In {} it's {} degrees with {}", place->name, Round(*temp),
                                  DescribeWeatherCode(static_cast<int>(*nowCode)));
    if (feels && std::abs(*feels - *temp) >= 3) out += std::format(", feeling like {}", Round(*feels));
    if (wind && *wind >= (imperial ? 20 : 30)) out += std::format(", and it's windy at {} {}", Round(*wind), windUnit);
    out += std::format(". Today has {}{}.", range, chance);
    return out;
}

std::optional<std::string> WeatherSkill::Handle(std::string_view request) {
    const auto query = ParseWeatherQuery(request);
    if (!query) return std::nullopt;
    auto report = Report(*query);
    if (!report) {
        spdlog::error("weather: {}", report.error());
        return "Sorry, I couldn't get the weather right now.";
    }
    return *report;
}

}  // namespace hc
