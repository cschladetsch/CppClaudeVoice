#include "skills/SpotifySkill.hpp"

#include "Actions.hpp"
#include "Config.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <format>
#include <thread>

namespace hc {
namespace {

using nlohmann::json;

HC_REGISTER_SKILL({.name = "spotify",
                   .description = "\"play some jazz\", \"play my Discover Weekly\", \"play songs by ...\" (Spotify)",
                   .summary = "play music from Spotify",
                   .group = "Music and sound",
                   .priority = 61,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<SpotifySkill>(OAuthToken{*OAuthFor(c.config, "spotify"), c.web}, c.web,
                                                             SystemDesktop());
                   }});

std::string Lower(std::string_view s) {
    std::string out{s};
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

std::string Str(const json& j, std::string_view key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

/// First item of search results[type + "s"].items that isn't null (Spotify pads with nulls).
const json* First(const json& results, std::string_view type) {
    const std::string key = std::string{type} + "s";
    if (!results.contains(key) || !results[key].contains("items") || !results[key]["items"].is_array()) return nullptr;
    for (const auto& item : results[key]["items"]) {
        if (item.is_object()) return &item;
    }
    return nullptr;
}

std::string ArtistsOf(const json& item) {
    if (!item.contains("artists") || !item["artists"].is_array() || item["artists"].empty()) return {};
    return Str(item["artists"][0], "name");
}

}  // namespace

std::optional<SpotifyRequest> ParseSpotifyRequest(std::string_view request) {
    std::string n = NormalizeRequest(request);
    while (!n.empty() && (n.back() == '?' || n.back() == '.' || n.back() == '!')) n.pop_back();
    const bool spotify = HasWord(n, "spotify");
    for (std::string_view tail : {" on spotify", " from spotify", " in spotify", " with spotify", " using spotify"}) {
        StripSuffix(n, tail);
    }
    bool lead = false;
    for (std::string_view p : {"play me ", "play ", "put on ", "listen to ", "i want to listen to ", "i want to hear ",
                               "let's listen to ", "shuffle ", "start playing "}) {
        if (StripPrefix(n, p)) {
            lead = true;
            break;
        }
    }
    if (!lead) return std::nullopt;
    // Bare "play", "play the music", "play the next song" are the media keys' job.
    if (OneOf(n, {"", "it", "music", "the music", "some music", "something", "the video", "video", "again", "next",
                  "previous", "next song", "the next song", "the previous song", "the last song", "that again",
                  "this again", "it again", "the song", "playing"}) &&
        !spotify) {
        return std::nullopt;
    }
    if (OneOf(n, {"a game", "a video", "the game", "chess", "games"}) || n.starts_with("a game")) return std::nullopt;

    SpotifyRequest r;
    StripPrefix(n, "some ");
    StripPrefix(n, "a bit of ");
    if (n == "something" || n == "music" || n.empty()) n = "my liked songs";
    if (OneOf(n, {"my liked songs", "liked songs", "my favourites", "my favorites", "my liked music", "my music",
                  "my likes"})) {
        r.kind = SpotifyRequest::Kind::MyPlaylist;
        r.query = "liked songs";
        return r;
    }
    if (StripPrefix(n, "my playlist ")) {
        r.kind = SpotifyRequest::Kind::MyPlaylist;
        r.query = n;
        return r;
    }
    if (StripPrefix(n, "the playlist ") || StripPrefix(n, "playlist ")) {
        r.kind = SpotifyRequest::Kind::Playlist;
        r.query = n;
        return r;
    }
    if (StripPrefix(n, "my ")) {
        StripSuffix(n, " playlist");
        r.kind = SpotifyRequest::Kind::MyPlaylist;
        r.query = n;
        return r;
    }
    if (StripSuffix(n, " playlist")) {
        StripPrefix(n, "the ");
        StripPrefix(n, "a ");
        r.kind = SpotifyRequest::Kind::Playlist;
        r.query = n;
        return r;
    }
    for (std::string_view p : {"songs by ", "music by ", "something by ", "anything by ", "the artist ", "tracks by "}) {
        if (StripPrefix(n, p)) {
            r.kind = SpotifyRequest::Kind::Artist;
            r.query = n;
            return r;
        }
    }
    if (StripPrefix(n, "the album ") || StripPrefix(n, "album ")) {
        r.kind = SpotifyRequest::Kind::Album;
        if (const auto by = n.rfind(" by "); by != std::string::npos) {
            r.artist = n.substr(by + 4);
            n.resize(by);
        }
        r.query = n;
        return r;
    }
    if (StripPrefix(n, "the song ") || StripPrefix(n, "the track ") || StripPrefix(n, "song ")) {
        r.kind = SpotifyRequest::Kind::Track;
    }
    if (const auto by = n.rfind(" by "); by != std::string::npos && by > 0) {
        r.artist = n.substr(by + 4);
        n.resize(by);
        r.kind = SpotifyRequest::Kind::Track;
    }
    r.query = n;
    return r;
}

SpotifySkill::SpotifySkill(OAuthToken token, WebFn web, std::shared_ptr<Desktop> desktop,
                           std::function<void(std::chrono::milliseconds)> sleep)
    : token_(std::move(token)), web_(std::move(web)), desktop_(std::move(desktop)), sleep_(std::move(sleep)) {
    if (!sleep_) sleep_ = [](std::chrono::milliseconds d) { std::this_thread::sleep_for(d); };
}

std::expected<json, std::string> SpotifySkill::Api(const std::string& method, const std::string& path,
                                                   const std::string& body) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto access = token_.Get();
        if (!access) return std::unexpected(access.error());
        WebRequest r{.method = method, .url = "https://api.spotify.com/v1" + path,
                     .headers = {{"Authorization", "Bearer " + *access}}, .body = body};
        if (method != "GET") r.headers.push_back({"Content-Type", "application/json"});
        auto response = web_(r);
        if (!response) return std::unexpected(response.error());
        lastStatus_ = response->status;
        if (response->status == 401 && attempt == 0) {
            token_.Invalidate();
            continue;
        }
        if (response->status >= 400) {
            return std::unexpected(std::format("HTTP {}: {}", response->status, response->body.substr(0, 200)));
        }
        if (response->body.empty()) return json::object();
        auto j = json::parse(response->body, nullptr, false);
        return j.is_discarded() ? json::object() : j;
    }
    return std::unexpected("not authorised");
}

std::expected<std::optional<SpotifySkill::Pick>, std::string> SpotifySkill::Find(const SpotifyRequest& r) {
    using Kind = SpotifyRequest::Kind;
    if (r.kind == Kind::MyPlaylist) {
        if (r.query == "liked songs") {
            // Liked Songs has no playlist URI: queue the most recent ones as tracks.
            auto liked = Api("GET", "/me/tracks?limit=50");
            if (!liked) return std::unexpected(liked.error());
            std::string uris;
            if ((*liked).contains("items")) {
                for (const auto& item : (*liked)["items"]) {
                    if (item.contains("track")) uris += (uris.empty() ? "" : ",") + json(Str(item["track"], "uri")).dump();
                }
            }
            if (uris.empty()) return std::optional<Pick>{};
            return std::optional<Pick>{Pick{.uri = "[" + uris + "]", .spoken = "your liked songs", .context = false}};
        }
        const std::string want = Lower(r.query);
        for (std::string path = "/me/playlists?limit=50"; !path.empty();) {
            auto page = Api("GET", path);
            if (!page) return std::unexpected(page.error());
            path.clear();
            if ((*page).contains("items")) {
                const json* partial = nullptr;
                for (const auto& p : (*page)["items"]) {
                    if (!p.is_object()) continue;
                    const std::string name = Lower(Str(p, "name"));
                    if (name == want) return std::optional<Pick>{Pick{Str(p, "uri"), "your playlist " + Str(p, "name"), true}};
                    if (!partial && name.find(want) != std::string::npos) partial = &p;
                }
                if (partial) {
                    return std::optional<Pick>{Pick{Str(*partial, "uri"), "your playlist " + Str(*partial, "name"), true}};
                }
            }
            const std::string next = Str(*page, "next");
            if (next.starts_with("https://api.spotify.com/v1")) path = next.substr(26);
        }
        // Not one of theirs (Discover Weekly no longer appears there for new apps): search instead.
    }
    std::string q = r.query;
    if (!r.artist.empty()) q += " artist:" + r.artist;
    std::string types;
    switch (r.kind) {
        case Kind::Playlist:
        case Kind::MyPlaylist: types = "playlist"; break;
        case Kind::Artist: types = "artist"; break;
        case Kind::Album: types = "album"; break;
        case Kind::Track: types = "track"; break;
        case Kind::Any: types = "artist,playlist,track"; break;
    }
    auto found = Api("GET", std::format("/search?q={}&type={}&limit=5", UrlEncode(q), types));
    if (!found) return std::unexpected(found.error());
    const std::string want = Lower(r.query);
    const json* artist = First(*found, "artist");
    const json* playlist = First(*found, "playlist");
    const json* track = First(*found, "track");
    const json* album = First(*found, "album");
    auto artistPick = [&] { return Pick{Str(*artist, "uri"), Str(*artist, "name"), true}; };
    auto trackPick = [&] {
        const std::string by = ArtistsOf(*track);
        return Pick{"[" + json(Str(*track, "uri")).dump() + "]",
                    by.empty() ? Str(*track, "name") : std::format("{} by {}", Str(*track, "name"), by), false};
    };
    auto playlistPick = [&] { return Pick{Str(*playlist, "uri"), "the playlist " + Str(*playlist, "name"), true}; };
    switch (r.kind) {
        case Kind::Artist:
            if (artist) return std::optional<Pick>{artistPick()};
            break;
        case Kind::Album:
            if (album) {
                const std::string by = ArtistsOf(*album);
                return std::optional<Pick>{Pick{Str(*album, "uri"),
                                                by.empty() ? Str(*album, "name") : std::format("{} by {}", Str(*album, "name"), by),
                                                true}};
            }
            break;
        case Kind::Track:
            if (track) return std::optional<Pick>{trackPick()};
            break;
        case Kind::Playlist:
        case Kind::MyPlaylist:
            if (playlist) return std::optional<Pick>{playlistPick()};
            break;
        case Kind::Any:
            // A band's name plays the band; a song's exact title the song; anything else (a genre, a mood) a playlist.
            if (artist && Lower(Str(*artist, "name")) == want) return std::optional<Pick>{artistPick()};
            if (track && Lower(Str(*track, "name")) == want) return std::optional<Pick>{trackPick()};
            if (playlist) return std::optional<Pick>{playlistPick()};
            if (track) return std::optional<Pick>{trackPick()};
            if (artist) return std::optional<Pick>{artistPick()};
            break;
    }
    return std::optional<Pick>{};
}

std::expected<void, std::string> SpotifySkill::Play(const Pick& pick) {
    const std::string body = pick.context ? json{{"context_uri", pick.uri}}.dump()
                                          : std::format("{{\"uris\":{}}}", pick.uri);
    auto played = Api("PUT", "/me/player/play", body);
    if (played) return {};
    if (lastStatus_ != 404) return std::unexpected(played.error());
    // No active device: wake one up (the desktop app, if need be), then play there.
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto devices = Api("GET", "/me/player/devices");
        if (!devices) return std::unexpected(devices.error());
        std::string id;
        if ((*devices).contains("devices")) {
            for (const auto& d : (*devices)["devices"]) {
                if (!d.value("is_restricted", false)) {
                    id = Str(d, "id");
                    if (Str(d, "type") == "Computer") break;  // prefer this PC
                }
            }
        }
        if (!id.empty()) {
            auto again = Api("PUT", "/me/player/play?device_id=" + UrlEncode(id), body);
            if (again) return {};
            return std::unexpected(again.error());
        }
        if (attempt == 0) {
            (void)desktop_->OpenUri("spotify:");
            sleep_(std::chrono::seconds{5});
        }
    }
    return std::unexpected("no Spotify device is open");
}

std::optional<std::string> SpotifySkill::Handle(std::string_view request) {
    const auto r = ParseSpotifyRequest(request);
    if (!r) return std::nullopt;
    if (!token_.Configured()) {
        std::string q = r->query;
        if (!r->artist.empty()) q += " " + r->artist;
        if (auto ok = desktop_->OpenUri("spotify:search:" + UrlEncode(q)); !ok) {
            spdlog::warn("spotify: {}", ok.error());
            return "Spotify isn't set up. Add your Spotify app keys to hey-computer.json, then run hey-computer --login spotify.";
        }
        return std::format("I've searched Spotify for {}. Sign me in to Spotify and I can play it directly.", q);
    }
    auto pick = Find(*r);
    if (!pick) {
        spdlog::warn("spotify: {}", pick.error());
        return "Sorry, I couldn't reach Spotify.";
    }
    if (!*pick) return std::format("I couldn't find {} on Spotify.", r->query);
    if (auto ok = Play(**pick); !ok) {
        spdlog::warn("spotify play: {}", ok.error());
        if (ok.error().find("PREMIUM") != std::string::npos || lastStatus_ == 403) {
            return "Spotify only lets apps start music on Premium accounts.";
        }
        return "I found it, but couldn't start it. Is Spotify open?";
    }
    return std::format("Playing {}.", (*pick)->spoken);
}

}  // namespace hc
