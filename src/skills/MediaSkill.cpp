#include "skills/MediaSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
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

std::string SpeakableMediaText(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        std::size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        len = std::min(len, text.size() - i);
        const std::string_view ch = text.substr(i, len);
        i += len;
        if (len == 4) continue;  // emoji and other astral symbols
        if (len == 3) {
            const unsigned cp = (c & 0x0Fu) << 12 | (static_cast<unsigned char>(ch[1]) & 0x3Fu) << 6 |
                                (static_cast<unsigned char>(ch[2]) & 0x3Fu);
            // Arrows, dingbats, misc symbols, variation selectors, zero-width joiners.
            if ((cp >= 0x2190 && cp <= 0x2BFF) || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0x200D || cp == 0x20E3) continue;
        }
        if (ch == "#") {  // drop the whole hashtag
            while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
            continue;
        }
        out += ch;
    }
    // Collapse spaces and trim leftover separators: "Funny cat |  " -> "Funny cat".
    std::string clean;
    for (char c : out) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!clean.empty() && clean.back() != ' ') clean.push_back(' ');
        } else {
            clean.push_back(c);
        }
    }
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '|' || clean.back() == '-' || clean.back() == ':' ||
                              clean.back() == ',')) {
        clean.pop_back();
    }
    return clean;
}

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
        Desktop::NowPlaying m = **media;
        m.title = SpeakableMediaText(m.title);
        m.artist = SpeakableMediaText(m.artist);
        if (m.title.empty() && m.artist.empty()) return "Something's playing, but it has no title I can read.";
        if (m.artist.empty()) return std::format("This is {}.", m.title);
        if (m.title.empty()) return std::format("This is {}.", m.artist);
        return std::format("This is {} by {}.", m.title, m.artist);
    }
    return std::nullopt;
}

}  // namespace hc
