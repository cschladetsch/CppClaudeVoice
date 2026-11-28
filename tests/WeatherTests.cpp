#include "skills/WeatherSkill.hpp"

#include <gtest/gtest.h>

#include <cctype>
#include <map>

using hc::WeatherQuery;

namespace {

constexpr std::string_view kForecast = R"({
  "current": {"temperature_2m": 21.4, "apparent_temperature": 17.2, "weather_code": 2, "wind_speed_10m": 12.0},
  "daily": {
    "time": ["2026-11-28", "2026-11-29", "2026-11-30", "2026-12-01", "2026-12-02", "2026-12-03", "2026-12-04"],
    "weather_code": [2, 61, 3, 0, 95, 71, 1],
    "temperature_2m_max": [25.2, 19.0, 22, 24, 26, 2, 20],
    "temperature_2m_min": [16.6, 12.4, 14, 15, 18, -3, 12],
    "precipitation_probability_max": [10, 80, 30, 0, 90, 70, null]
  }
})";

/// Records URLs and answers from a table keyed by URL prefix.
struct FakeNet {
    std::map<std::string, std::string> routes;
    std::vector<std::string> calls;
    hc::FetchFn Fn() {
        return [this](const std::string& url) -> std::expected<std::string, std::string> {
            calls.push_back(url);
            std::string lower = url;
            for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const std::string* best = nullptr;
            std::size_t bestLen = 0;
            for (const auto& [prefix, body] : routes) {  // longest prefix wins
                if (lower.starts_with(prefix) && prefix.size() >= bestLen) {
                    best = &body;
                    bestLen = prefix.size();
                }
            }
            if (best == nullptr) return std::unexpected("offline");
            return *best;
        };
    }
};

FakeNet Net() {
    FakeNet net;
    net.routes["https://api.open-meteo.com/"] = std::string{kForecast};
    net.routes["https://get.geojs.io/"] =
        R"({"city":"Sydney","country_code":"AU","latitude":"-33.8591","longitude":"151.2002"})";
    net.routes["https://geocoding-api.open-meteo.com/v1/search?name=paris&"] =
        R"({"results":[{"name":"Paris","latitude":48.85,"longitude":2.35,"country_code":"FR"}]})";
    net.routes["https://geocoding-api.open-meteo.com/v1/search?name=new+york&"] =
        R"({"results":[{"name":"New York","latitude":40.71,"longitude":-74.0,"country_code":"US"}]})";
    net.routes["https://geocoding-api.open-meteo.com/"] = R"({"generationtime_ms":0.1})";  // no results
    return net;
}

}  // namespace

TEST(WeatherQuery, RecognisesRequests) {
    for (auto s : {"What's the weather?", "what is the weather like", "weather", "will it rain today",
                   "what's the forecast for tomorrow", "how hot is it outside", "do I need an umbrella",
                   "what's the weather in Paris"}) {
        EXPECT_TRUE(hc::ParseWeatherQuery(s)) << s;
    }
    for (auto s : {"why is the weather so hard to predict", "what is the temperature of the sun", "tell me a joke",
                   "explain the climate", "set a timer"}) {
        EXPECT_FALSE(hc::ParseWeatherQuery(s)) << s;
    }
}

TEST(WeatherQuery, ExtractsPlaceDayAndKind) {
    auto q = hc::ParseWeatherQuery("What's the weather going to be like in New York tomorrow?");
    ASSERT_TRUE(q);
    EXPECT_EQ(q->place, "new york");
    EXPECT_FALSE(q->current);
    EXPECT_EQ(q->dayOffset, 1);

    q = hc::ParseWeatherQuery("will it rain in paris on friday");
    ASSERT_TRUE(q);
    EXPECT_EQ(q->ask, WeatherQuery::Ask::Rain);
    EXPECT_EQ(q->place, "paris");
    EXPECT_EQ(q->weekday, 5u);

    q = hc::ParseWeatherQuery("what's the weather like here");
    ASSERT_TRUE(q);
    EXPECT_TRUE(q->place.empty());
    EXPECT_TRUE(q->current);

    q = hc::ParseWeatherQuery("whats the forecast for the week");
    ASSERT_TRUE(q);
    EXPECT_TRUE(q->place.empty());
}

TEST(Weather, CurrentConditionsAtHomeFromIp) {
    auto net = Net();
    hc::WeatherSkill skill{net.Fn(), {}};
    EXPECT_EQ(skill.Handle("what's the weather"),
              "In Sydney it's 21 degrees with partly cloudy skies, feeling like 17. Today has a high of 25 and a low "
              "of 17.");
    ASSERT_GE(net.calls.size(), 2u);
    EXPECT_TRUE(net.calls[0].starts_with("https://get.geojs.io/"));
    EXPECT_NE(net.calls[1].find("latitude=-33.8591&longitude=151.2002"), std::string::npos);
    EXPECT_EQ(net.calls[1].find("fahrenheit"), std::string::npos);

    // Home is cached.
    net.calls.clear();
    ASSERT_TRUE(skill.Handle("weather"));
    EXPECT_EQ(net.calls.size(), 1u);
}

TEST(Weather, TomorrowElsewhere) {
    auto net = Net();
    hc::WeatherSkill skill{net.Fn(), {}};
    EXPECT_EQ(skill.Handle("what's the weather in Paris tomorrow"),
              "Tomorrow in Paris, expect light rain, with a high of 19 and a low of 12, and an 80 percent chance of "
              "rain.");
}

TEST(Weather, RainVerdictAndWeekday) {
    auto net = Net();
    hc::WeatherSkill skill{net.Fn(), {}};
    auto r = skill.Handle("will it rain on Wednesday");
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->starts_with("Yes, rain looks likely. On Wednesday in Sydney, expect thunderstorms")) << *r;
    r = skill.Handle("will it rain on Tuesday");
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->starts_with("Probably not.")) << *r;
}

TEST(Weather, UsUsesFahrenheit) {
    auto net = Net();
    hc::WeatherSkill skill{net.Fn(), {}};
    ASSERT_TRUE(skill.Handle("weather in new york"));
    EXPECT_NE(net.calls.back().find("temperature_unit=fahrenheit"), std::string::npos);

    hc::WeatherSkill metric{net.Fn(), {.location = "", .units = hc::Units::Metric}};
    ASSERT_TRUE(metric.Handle("weather in new york"));
    EXPECT_EQ(net.calls.back().find("fahrenheit"), std::string::npos);
}

TEST(Weather, ConfiguredLocation) {
    auto net = Net();
    hc::WeatherSkill skill{net.Fn(), {.location = "-33.87, 151.21", .units = hc::Units::Auto}};
    ASSERT_TRUE(skill.Handle("what's the temperature"));
    EXPECT_NE(net.calls[0].find("latitude=-33.8700&longitude=151.2100"), std::string::npos);

    auto net2 = Net();
    hc::WeatherSkill named{net2.Fn(), {.location = "Paris France", .units = hc::Units::Auto}};
    auto r = named.Handle("weather");
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->starts_with("In Paris")) << *r;  // fell back from "paris france" to "paris"
}

TEST(Weather, FailuresAreSpokenPolitely) {
    FakeNet offline;
    hc::WeatherSkill skill{offline.Fn(), {}};
    EXPECT_NE(skill.Handle("what's the weather")->find("couldn't work out where you are"), std::string::npos);

    auto net = Net();
    hc::WeatherSkill skill2{net.Fn(), {}};
    EXPECT_EQ(skill2.Handle("weather in atlantis"), "Sorry, I couldn't find a place called atlantis.");
}

TEST(Weather, Codes) {
    EXPECT_EQ(hc::DescribeWeatherCode(0), "clear skies");
    EXPECT_EQ(hc::DescribeWeatherCode(65), "heavy rain");
    EXPECT_EQ(hc::DescribeWeatherCode(99), "thunderstorms with hail");
    EXPECT_EQ(hc::DescribeWeatherCode(1234), "mixed weather");
}

TEST(Weather, LatLon) {
    auto p = hc::ParseLatLon("51.5, -0.12");
    ASSERT_TRUE(p);
    EXPECT_DOUBLE_EQ(p->latitude, 51.5);
    EXPECT_FALSE(hc::ParseLatLon("London"));
    EXPECT_FALSE(hc::ParseLatLon("91, 0"));
}
