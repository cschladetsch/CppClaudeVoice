#pragma once

#include "Config.hpp"
#include "Skill.hpp"

#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace hc {

/// What a weather request asks for.
struct WeatherQuery {
    enum class Ask { General, Rain, Snow, Temperature };
    Ask ask = Ask::General;
    bool current = true;              // no day named: conditions now, plus today's range
    int dayOffset = 0;                // 0 today, 1 tomorrow (when !current and !weekday)
    std::optional<unsigned> weekday;  // 0 = Sunday ... 6 = Saturday
    std::string place;                // "" = home
};

/// nullopt if the request isn't about the weather.
std::optional<WeatherQuery> ParseWeatherQuery(std::string_view request);

/// WMO weather interpretation code -> "light rain", "partly cloudy skies", ...
std::string_view DescribeWeatherCode(int code);

struct Place {
    std::string name;  // spoken, e.g. "Sydney"
    double latitude = 0;
    double longitude = 0;
    std::string countryCode;  // "AU", "US", ...; may be empty
};

/// "-33.87, 151.21" -> Place; nullopt otherwise.
std::optional<Place> ParseLatLon(std::string_view text);

struct WeatherOptions {
    std::string location;  // --location: a place name or "lat,lon"; "" = detect from IP
    Units units = Units::Auto;
};

/// Live weather from Open-Meteo (free, no API key). Places are found with
/// the Open-Meteo geocoding API; with no --location, home is found from the
/// public IP address (geojs.io, falling back to ipwho.is). Both are cached.
class WeatherSkill final : public ISkill {
public:
    WeatherSkill(FetchFn fetch, WeatherOptions options) : fetch_(std::move(fetch)), options_(std::move(options)) {}
    std::string_view Name() const override { return "weather"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// The forecast as a sentence (exposed for tests).
    std::expected<std::string, std::string> Report(const WeatherQuery& query);

private:
    std::expected<Place, std::string> Home();
    std::expected<Place, std::string> Geocode(std::string_view name);

    FetchFn fetch_;
    WeatherOptions options_;
    std::optional<Place> home_;
};

}  // namespace hc
