#include "skills/MediaSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "media",
                   .description = "play, pause, next, previous, \"what's playing\"",
                   .priority = 62,
                   .make = [](const SkillContext&) { return std::make_unique<MediaSkill>(SystemDesktop()); }});

bool IsPlayPause(std::string_view n) {
    return OneOf(n, {"play", "pause", "resume", "unpause", "play music", "pause music", "resume music", "play the music",
                     "pause the music", "resume the music", "pause the song", "pause this", "pause it", "play it",
                     "resume playing", "resume playback", "pause playback", "keep playing", "continue playing",
                     "start the music", "stop the music", "stop music", "pause the video", "play the video",
                     "pause video", "play video", "stop the song", "stop playing", "hold the music"});
}

bool IsNext(std::string_view n) {
    return OneOf(n, {"next", "next song", "next track", "skip", "skip this", "skip song", "skip this song",
                     "skip the song", "skip track", "skip this track", "play the next song", "play next",
                     "next one", "skip it", "skip ahead"});
}

bool IsPrevious(std::string_view n) {
    return OneOf(n, {"previous", "previous song", "previous track", "last song", "last track", "go back a song",
                     "back a song", "play the previous song", "play the last song", "go back", "song before",
                     "the song before", "play that again", "restart the song", "restart this song"});
}

bool IsWhatsPlaying(std::string_view n) {
    return OneOf(n, {"what's playing", "what is playing", "what's this song", "what is this song", "what song is this",
                     "what song is playing", "what's the song", "what is the song", "who sings this",
                     "who is singing", "who's singing", "what am i listening to", "what's this track",
                     "what track is this", "name this song", "what's on", "what's playing now",
                     "who's this", "who is this artist", "what is this music", "what's this music"});
}

}  // namespace

std::optional<std::string> MediaSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    std::optional<Desktop::MediaKey> key;
    std::string reply;
    if (IsPlayPause(n)) {
        key = Desktop::MediaKey::PlayPause;
        reply = "";  // the music starting or stopping says it all
    } else if (IsNext(n)) {
        key = Desktop::MediaKey::Next;
        reply = "Skipping.";
    } else if (IsPrevious(n)) {
        key = Desktop::MediaKey::Previous;
        reply = "Going back.";
    }
    if (key) {
        if (auto ok = desktop_->PressMediaKey(*key); !ok) {
            spdlog::warn("media key: {}", ok.error());
            return "Sorry, I couldn't control the music.";
        }
        return reply.empty() ? std::string{"Okay."} : reply;
    }
    if (IsWhatsPlaying(n)) {
        auto media = desktop_->CurrentMedia();
        if (!media) {
            spdlog::warn("now playing: {}", media.error());
            return "Sorry, I couldn't tell what's playing.";
        }
        if (!*media) return "Nothing seems to be playing.";
        const auto& m = **media;
        if (m.artist.empty()) return std::format("This is {}.", m.title);
        if (m.title.empty()) return std::format("This is {}.", m.artist);
        return std::format("This is {} by {}.", m.title, m.artist);
    }
    return std::nullopt;
}

}  // namespace hc
