#pragma once

#include "Desktop.hpp"
#include "OAuth.hpp"
#include "Skill.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace hc {

/// What "play ..." asks Spotify for.
struct SpotifyRequest {
    enum class Kind { Any, Playlist, MyPlaylist, Artist, Album, Track };
    Kind kind = Kind::Any;
    std::string query;   // "jazz", "discover weekly", "miles davis"
    std::string artist;  // for "so what by miles davis"
};
/// nullopt: not a Spotify request (a bare "play" is for the media keys).
std::optional<SpotifyRequest> ParseSpotifyRequest(std::string_view request);

/// "play some jazz", "play my Discover Weekly", "play Kind of Blue by Miles
/// Davis", "play songs by Taylor Swift on Spotify". With a Spotify app's
/// keys and a refresh token (hey-computer --login spotify) it plays through
/// the Web API (Premium); without them it opens a Spotify search.
class SpotifySkill final : public ISkill {
public:
    SpotifySkill(OAuthToken token, WebFn web, std::shared_ptr<Desktop> desktop,
                 std::function<void(std::chrono::milliseconds)> sleep = {});
    std::string_view Name() const override { return "spotify"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    struct Pick {
        std::string uri;        // spotify:playlist:..., spotify:track:...
        std::string spoken;     // "the playlist Jazz Classics", "So What by Miles Davis"
        bool context = true;    // play as context_uri (playlist/album/artist) or uris (track)
    };
    std::expected<nlohmann::json, std::string> Api(const std::string& method, const std::string& path,
                                                   const std::string& body = {});
    std::expected<std::optional<Pick>, std::string> Find(const SpotifyRequest& r);
    std::expected<void, std::string> Play(const Pick& pick);

    OAuthToken token_;
    WebFn web_;
    std::shared_ptr<Desktop> desktop_;
    std::function<void(std::chrono::milliseconds)> sleep_;
    int lastStatus_ = 0;
};

}  // namespace hc
