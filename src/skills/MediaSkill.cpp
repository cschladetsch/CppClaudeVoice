#include "skills/MediaSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <string>
#include <vector>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "media",
                   .description = "play, pause, \"stop the music\", next, previous, \"what's playing\"",
                   .summary = "play, pause and skip music",
                   .group = "Music and sound",
                   .priority = 62,
                   .make = [](const SkillContext&) { return std::make_unique<MediaSkill>(SystemDesktop()); }});

bool In(std::string_view w, std::initializer_list<std::string_view> set) { return OneOf(w, set); }

/// Play or pause, said any natural way: a verb, then optionally "playing",
/// then what to act on ("the music", "this song", "it", "spotify"), then
/// optionally "for a moment". "Stop playing music", "pause the video",
/// "turn the music off" and "resume" all match; "play despacito" and a bare
/// "stop" (the barge-in word) don't. The media key toggles, so play and
/// pause are one intent.
bool IsPlayPause(std::string_view n) {
    std::string s{n};
    // "turn the music off" -> "turn off the music".
    for (std::string_view verb : {"turn ", "switch "}) {
        for (std::string_view end : {" back on", " off", " on"}) {
            if (s.starts_with(verb) && s.ends_with(end) && s.size() > verb.size() + end.size()) {
                const std::string middle = s.substr(verb.size(), s.size() - verb.size() - end.size());
                s = std::string{verb} + std::string{end.substr(end.rfind(' ') + 1)} + " " + middle;
                break;
            }
        }
    }
    const std::vector<std::string> w = SplitWords(s);
    if (w.empty()) return false;

    std::size_t i = 0;
    bool barePrefersMedia = false;  // "play", "pause": fine on their own
    bool needsMediaWord = false;    // "stop it" is the barge-in, "stop the music" isn't
    const auto two = w.size() >= 2 ? w[0] + " " + w[1] : std::string{};
    if (In(w[0], {"play", "pause", "resume", "unpause"})) {
        barePrefersMedia = true;
        i = 1;
    } else if (In(two, {"turn off", "turn on", "switch off", "switch on", "put on", "start up"})) {
        needsMediaWord = true;
        i = 2;
    } else if (In(w[0], {"stop", "hold", "halt", "freeze", "kill", "cut", "continue", "keep", "start"})) {
        needsMediaWord = true;
        i = 1;
    } else {
        return false;
    }
    if (i == w.size()) return barePrefersMedia;

    bool media = false;
    if (In(w[i], {"playing", "playback"})) {
        media = true;
        ++i;
    }
    if (i < w.size() && In(w[i], {"the", "this", "that", "my", "some", "our", "your"})) {
        ++i;
        if (i == w.size()) return false;  // "play the"
        if (!In(w[i], {"music", "song", "songs", "track", "tune", "tunes", "video", "audio", "podcast", "playback",
                       "media", "album", "playlist", "spotify", "youtube", "radio"})) {
            return false;  // "play the beatles"
        }
        media = true;
        ++i;
    } else if (i < w.size() && In(w[i], {"music", "song", "songs", "track", "tune", "tunes", "video", "audio",
                                         "podcast", "media", "spotify", "youtube", "radio"})) {
        media = true;
        ++i;
    } else if (i < w.size() && In(w[i], {"it", "this", "that"})) {
        if (needsMediaWord && !media) return false;  // "stop it", "start that"
        ++i;
    }
    if (i + 1 < w.size() && w[i] == "on" && In(w[i + 1], {"spotify", "youtube"})) i += 2;
    if (i + 2 < w.size() && w[i] == "for" && In(w[i + 1], {"a", "one"}) &&
        In(w[i + 2], {"moment", "second", "sec", "bit", "minute", "while"})) {
        i += 3;
    } else if (i + 1 < w.size() && w[i] == "a" && In(w[i + 1], {"moment", "second", "sec", "bit"})) {
        i += 2;
    }
    if (i < w.size() && In(w[i], {"again", "now"})) ++i;
    if (i != w.size()) return false;  // something else was asked for
    return media || barePrefersMedia;
}

bool IsNext(std::string_view n) {
    return OneOf(n, {"next", "next song", "next track", "skip", "skip this", "skip song", "skip this song",
                     "skip the song", "skip track", "skip this track", "play the next song", "play next", "skip to the next song",
                     "go to the next song", "next video",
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
    // Next and previous first: "play that again" is previous, not play.
    if (IsNext(n)) {
        key = Desktop::MediaKey::Next;
        reply = "Skipping.";
    } else if (IsPrevious(n)) {
        key = Desktop::MediaKey::Previous;
        reply = "Going back.";
    } else if (IsPlayPause(n)) {
        key = Desktop::MediaKey::PlayPause;
        reply = "";  // the music starting or stopping says it all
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
