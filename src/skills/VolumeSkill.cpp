#include "skills/VolumeSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "volume",
                   .description = "\"set the volume to 3\", \"louder\", \"mute\", \"what's the volume\"",
                   .summary = "change the volume or mute other apps",
                   .group = "Music and sound",
                   .priority = 60,
                   .make = [](const SkillContext&) { return std::make_unique<VolumeSkill>(MakeSystemVolume()); }});

constexpr float kStep = 0.1f;

/// "3" -> 3 out of 10; "30" / "30 percent" -> 30%; "max" -> 100%.
std::optional<VolumeRequest> ParseLevel(const std::vector<std::string>& w, std::size_t from) {
    for (std::size_t i = from; i < w.size(); ++i) {
        if (OneOf(w[i], {"max", "maximum", "full", "loudest"})) return VolumeRequest{VolumeRequest::Kind::Set, 1.0f, false};
        if (OneOf(w[i], {"min", "minimum", "zero", "nothing"}) && !(i + 1 < w.size() && w[i + 1] == "percent")) {
            return VolumeRequest{VolumeRequest::Kind::Set, 0.0f, false};
        }
        std::string word = w[i];
        bool percent = false;
        if (word.ends_with('%')) {
            word.pop_back();
            percent = true;
        }
        std::vector<std::string> one{word};
        auto num = ParseNumberAt(word == w[i] ? w : one, word == w[i] ? i : 0);
        if (!num || w[i] == "a" || w[i] == "an") continue;
        const std::size_t next = word == w[i] ? num->next : i + 1;
        if (next < w.size() && (w[next] == "percent" || w[next] == "per")) percent = true;
        const bool outOfTen = next + 2 < w.size() && w[next] == "out" && w[next + 1] == "of";
        double v = num->value;
        if (percent || (v > 10 && !outOfTen)) v /= 100.0;
        else v /= 10.0;  // the usual "volume to 3"
        if (v < 0 || v > 1) return std::nullopt;
        return VolumeRequest{VolumeRequest::Kind::Set, static_cast<float>(v), percent};
    }
    return std::nullopt;
}

std::string Spoken(float level, bool percent) {
    const long pct = std::lround(level * 100.0f);
    if (percent || pct % 10 != 0) return std::format("{} percent", pct);
    return std::format("{}", pct / 10);  // "3" out of 10
}

}  // namespace

std::optional<VolumeRequest> ParseVolumeRequest(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    const auto w = SplitWords(n);
    const bool aLot = AnyPhrase(n, {"a lot", "lots", "way up", "way down", "much"});
    const float step = aLot ? 2 * kStep : kStep;
    const bool aboutSound = AnyWord(n, {"volume", "sound", "audio", "speakers", "it"});

    // Mute is the system's master output: everything the computer plays.
    if (OneOf(n, {"unmute", "unmute it", "unmute the sound", "unmute sound", "unmute the volume", "unmute audio",
                  "unmute the audio", "unmute everything", "unmute the computer", "unmute the pc", "unmute all",
                  "unmute the speakers", "unmute the speaker", "sound on", "turn the sound on",
                  "turn the sound back on"})) {
        return VolumeRequest{VolumeRequest::Kind::Unmute};
    }
    if (OneOf(n, {"mute", "mute it", "mute the sound", "mute sound", "mute the volume", "mute audio", "mute the audio",
                  "mute everything", "mute the computer", "mute the pc", "mute all", "mute all sound",
                  "mute all audio", "mute the speakers", "mute the speaker", "silence", "sound off",
                  "turn the sound off", "turn off the sound", "turn off all sound"})) {
        return VolumeRequest{VolumeRequest::Kind::Mute};
    }
    if (OneOf(n, {"louder", "turn it up", "turn up", "volume up", "turn up the volume", "turn the volume up",
                  "increase the volume", "raise the volume", "louder please", "a bit louder", "turn it up a lot",
                  "turn the volume up a lot", "much louder", "make it louder"})) {
        return VolumeRequest{VolumeRequest::Kind::Change, step};
    }
    if (OneOf(n, {"quieter", "softer", "turn it down", "turn down", "volume down", "turn down the volume",
                  "turn the volume down", "decrease the volume", "lower the volume", "a bit quieter",
                  "turn it down a lot", "turn the volume down a lot", "much quieter", "make it quieter"})) {
        return VolumeRequest{VolumeRequest::Kind::Change, -step};
    }
    if (HasWord(n, "of") && !HasPhrase(n, "out of")) return std::nullopt;  // "the volume of a sphere"
    if (AnyPhrase(n, {"what's the volume", "what is the volume", "how loud is it", "current volume",
                      "what volume is it"})) {
        return VolumeRequest{VolumeRequest::Kind::Query};
    }
    // "set (the) volume to 3", "volume 40 percent", "turn the volume to max", "change the sound to 5".
    if (!HasWord(n, "volume") && !(aboutSound && AnyWord(n, {"set", "turn", "change", "put"}))) return std::nullopt;
    for (std::size_t i = 0; i < w.size(); ++i) {
        if (OneOf(w[i], {"volume", "sound", "audio", "to", "at"})) {
            if (auto r = ParseLevel(w, i + 1)) return r;
        }
    }
    return std::nullopt;
}

std::optional<std::string> VolumeSkill::Handle(std::string_view request) {
    const auto req = ParseVolumeRequest(request);
    if (!req) return std::nullopt;
    auto fail = [](const std::string& why) {
        spdlog::warn("volume: {}", why);
        return std::string{"Sorry, I couldn't change the volume."};
    };
    switch (req->kind) {
        case VolumeRequest::Kind::Mute:
            if (auto ok = volume_->SetMuted(true); !ok) return fail(ok.error());
#if defined(_WIN32)
            return "Okay, everything else is muted.";
#else
            return "Muted.";
#endif
        case VolumeRequest::Kind::Unmute:
            if (auto ok = volume_->SetMuted(false); !ok) return fail(ok.error());
            return "Sound is back on.";
        case VolumeRequest::Kind::Query: {
            auto level = volume_->Get();
            if (!level) {
                spdlog::warn("volume: {}", level.error());
                return std::string{"Sorry, I can't read the volume on this system."};
            }
            const auto muted = volume_->Muted();
            return std::format("The volume is {}{}.", Spoken(*level, false), muted && *muted ? ", and muted" : "");
        }
        case VolumeRequest::Kind::Set: {
            if (auto ok = volume_->Set(req->level); !ok) return fail(ok.error());
            if (req->level > 0) (void)volume_->SetMuted(false);  // "volume 5" should be audible
            return std::format("Volume set to {}.", Spoken(req->level, req->percent));
        }
        case VolumeRequest::Kind::Change: {
            auto level = volume_->Get();
            if (!level) return fail(level.error());
            // Snap to the 10-step grid so "louder" from 0.33 lands on 0.4, not 0.43.
            const float target = std::clamp(std::round((*level + req->level) * 10.0f) / 10.0f, 0.0f, 1.0f);
            if (auto ok = volume_->Set(target); !ok) return fail(ok.error());
            if (target > 0) (void)volume_->SetMuted(false);
            if (target >= 1.0f && req->level > 0) return std::string{"That's as loud as it goes."};
            return std::format("Volume {} to {}.", req->level > 0 ? "up" : "down", Spoken(target, false));
        }
    }
    return std::nullopt;
}

}  // namespace hc
