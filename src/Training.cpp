#include "Training.hpp"

#include "WakeWord.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <fstream>

namespace hc {

using nlohmann::json;

std::vector<std::string> SpokenWords(std::string_view s) {
    std::vector<std::string> out;
    std::string w;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '\'') {
            w.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else if (!w.empty()) {
            out.push_back(std::move(w));
            w.clear();
        }
    }
    if (!w.empty()) out.push_back(std::move(w));
    return out;
}

std::string SpokenPart(std::string_view text);

namespace {

/// The prompt's words after its wake word, if it starts with one.
std::string WithoutWake(const std::string& text, const Config& config) {
    const std::string said = SpokenPart(text);
    WakePhrases wake{config.wakeWords};
    if (auto m = wake.Find(said)) return m->remainder;
    return said;
}

/// Share of expected's words that heard has (in any order): a forgiving
/// "did it get the gist", since whisper's punctuation and contractions vary.
double Overlap(std::string_view expected, std::string_view heard) {
    const auto e = SpokenWords(expected);
    auto h = SpokenWords(heard);
    if (e.empty()) return h.empty() ? 1.0 : 0.0;
    std::size_t found = 0;
    for (const auto& w : e) {
        if (auto it = std::ranges::find(h, w); it != h.end()) {
            ++found;
            h.erase(it);
        }
    }
    return static_cast<double>(found) / static_cast<double>(e.size());
}

std::string Join(const std::vector<std::string>& words, std::size_t from, std::size_t count) {
    std::string out;
    for (std::size_t i = from; i < std::min(words.size(), from + count); ++i) out += (out.empty() ? "" : " ") + words[i];
    return out;
}

}  // namespace

std::vector<TrainingPrompt> TrainingPrompts(const Config& config) {
    std::string wake = config.wakeWords.empty() ? std::string{"computer"} : config.wakeWords.front();
    if (!wake.empty()) wake[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(wake[0])));
    using E = TrainingClip::Expect;
    return {
        {E::Wake, wake},
        {E::Command, wake + ", what time is it"},
        {E::Wake, wake + " (a little quieter, or from further away)"},
        {E::Command, wake + ", what's the weather like tomorrow"},
        {E::Ignore, "I'll put the kettle on in a minute"},
        {E::Command, wake + ", set a timer for ten minutes"},
        {E::Wake, wake + " (as you'd say it from across the room)"},
        {E::Command, wake + ", turn the volume down a bit"},
        {E::Ignore, "Did you see the game last night?"},
        {E::Command, wake + ", what's on my calendar today"},
        {E::Command, wake + " ... (pause for a second) ... what's the time in London"},
        {E::Ignore, "Can you pass me that, please?"},
    };
}

std::string_view ExpectName(TrainingClip::Expect e) {
    switch (e) {
        case TrainingClip::Expect::Wake: return "wake";
        case TrainingClip::Expect::Command: return "command";
        case TrainingClip::Expect::Ignore: return "ignore";
    }
    return "command";
}

std::optional<TrainingClip::Expect> ExpectFromName(std::string_view n) {
    if (n == "wake") return TrainingClip::Expect::Wake;
    if (n == "command") return TrainingClip::Expect::Command;
    if (n == "ignore") return TrainingClip::Expect::Ignore;
    return std::nullopt;
}

/// The words to say, without stage directions in brackets.
std::string SpokenPart(std::string_view text) {
    std::string out;
    int depth = 0;
    for (char c : text) {
        if (c == '(') ++depth;
        else if (c == ')' && depth > 0) --depth;
        else if (depth == 0 && c != '.') out.push_back(c);
    }
    return out;
}

std::vector<std::string> ExpectedQuestions(const TrainingClip& clip, const Config& config) {
    if (clip.expect != TrainingClip::Expect::Command) return {};
    return {WithoutWake(clip.text, config)};
}

bool ClipRight(const TrainingClip& clip, const Config& config) {
    const auto& r = clip.record;
    switch (clip.expect) {
        case TrainingClip::Expect::Ignore: return !r.woke;
        case TrainingClip::Expect::Wake: return r.woke && r.question.empty();
        case TrainingClip::Expect::Command:
            return r.woke && Overlap(WithoutWake(clip.text, config), r.question) >= 0.75;
    }
    return false;
}

json Tuning::ToJson() const {
    json j{{"right", right}, {"total", total}, {"notes", notes}, {"changes", Changes()}};
    return j;
}

json Tuning::Changes() const {
    json c = json::object();
    if (sileroThreshold) c["silero-threshold"] = std::round(*sileroThreshold * 100.0f) / 100.0f;
    if (questionSilenceMs) c["question-silence-ms"] = *questionSilenceMs;
    if (!wakeWords.empty()) c["wake-word"] = wakeWords.size() == 1 ? json(wakeWords[0]) : json(wakeWords);
    return c;
}

Tuning TuneListening(std::span<const TrainingClip> clips, const Config& config, std::span<const UtteranceRecord> noise) {
    Tuning t;
    t.total = static_cast<int>(clips.size());
    for (const auto& c : clips) t.right += ClipRight(c, config) ? 1 : 0;

    // 1. Your voice should pass the voice detector, every time.
    float quietest = 1.0f;
    int missedVoice = 0;
    for (const auto& c : clips) {
        if (c.expect == TrainingClip::Expect::Ignore || !c.record.voiceScore) continue;
        quietest = std::min(quietest, *c.record.voiceScore);
        if (c.record.voice == false) ++missedVoice;
    }
    if (missedVoice > 0) {
        float loudestNoise = 0.0f;
        for (const auto& n : noise) {
            if (n.voice == false && n.voiceScore) loudestNoise = std::max(loudestNoise, *n.voiceScore);
        }
        float wanted = std::clamp(quietest * 0.9f, 0.1f, config.sileroThreshold);
        if (wanted <= loudestNoise) {
            t.notes.push_back(std::format("Some of your speech scores as low as the room's noise ({:.2f} vs {:.2f}); "
                                          "a closer or better microphone would help more than a setting.",
                                          quietest, loudestNoise));
            wanted = std::max(wanted, std::min(loudestNoise + 0.02f, config.sileroThreshold));
        }
        if (wanted < config.sileroThreshold) {
            t.sileroThreshold = wanted;
            t.notes.push_back(std::format("The voice detector missed you {} time{}: lowering its threshold from "
                                          "{:.2f} to {:.2f}.",
                                          missedVoice, missedVoice == 1 ? "" : "s", config.sileroThreshold, wanted));
        }
    }

    // 2. A command cut short: the start was heard, the end wasn't.
    int cutOff = 0;
    for (const auto& c : clips) {
        if (c.expect != TrainingClip::Expect::Command || !c.record.woke) continue;
        const auto want = SpokenWords(WithoutWake(c.text, config));
        const auto got = SpokenWords(c.record.question);
        if (!got.empty() && got.size() * 10 < want.size() * 7 && Overlap(Join(want, 0, got.size()), c.record.question) >= 0.6) {
            ++cutOff;
        }
    }
    if (cutOff > 0) {
        const int now = static_cast<int>(config.questionSilence.count());
        t.questionSilenceMs = std::min(now + 400, 3000);
        if (*t.questionSilenceMs > now) {
            t.notes.push_back(std::format("It stopped listening before you'd finished {} time{}: waiting {} ms of "
                                          "silence instead of {}.",
                                          cutOff, cutOff == 1 ? "" : "s", *t.questionSilenceMs, now));
        } else {
            t.questionSilenceMs.reset();
        }
    }

    // 3. The wake word said but not recognised: learn how whisper hears it.
    WakePhrases wake{config.wakeWords};
    std::vector<std::string> extra;
    for (const auto& c : clips) {
        if (c.expect == TrainingClip::Expect::Ignore || c.record.woke || !c.record.voice.value_or(true)) continue;
        const auto heard = SpokenWords(c.record.heard);
        const auto words = SpokenWords(config.wakeWords.front());
        if (heard.empty()) continue;
        // As many words as the wake phrase has, from the start of what it heard.
        std::string alias = Join(heard, 0, std::max<std::size_t>(words.size(), 1));
        if (alias.size() < 3 || wake.Find(alias) || std::ranges::contains(extra, alias)) continue;
        // Never something that one of the "not for you" lines would have woken it with.
        const bool clashes = std::ranges::any_of(clips, [&](const TrainingClip& o) {
            return o.expect == TrainingClip::Expect::Ignore && WakePhrases{{alias}}.Find(o.record.heard);
        });
        if (!clashes) extra.push_back(alias);
    }
    if (!extra.empty()) {
        t.wakeWords = config.wakeWords;
        t.wakeWords.insert(t.wakeWords.end(), extra.begin(), extra.end());
        std::string list;
        for (const auto& e : extra) list += (list.empty() ? "\"" : ", \"") + e + "\"";
        t.notes.push_back(std::format("Whisper heard your wake word as {}: it will answer to that too.", list));
    }

    int falseWakes = 0;
    for (const auto& c : clips) falseWakes += c.expect == TrainingClip::Expect::Ignore && c.record.woke ? 1 : 0;
    if (falseWakes > 0) {
        t.notes.push_back(std::format("It woke {} time{} when it shouldn't have. If that happens in real use, a "
                                      "longer or rarer wake word helps (\"hey computer\").",
                                      falseWakes, falseWakes == 1 ? "" : "s"));
    }
    if (t.notes.empty()) t.notes.push_back("It heard you right every time; nothing needs changing.");
    return t;
}

std::expected<void, std::string> ApplySettings(const std::filesystem::path& file, const json& changes) {
    json all = json::object();
    if (std::ifstream in{file}) {
        all = json::parse(in, nullptr, /*allow_exceptions=*/false, /*ignore_comments=*/true);
        if (all.is_discarded() || !all.is_object()) {
            return std::unexpected(std::format("{} isn't a JSON object, so it was left alone", file.string()));
        }
    }
    for (const auto& [k, v] : changes.items()) all[k] = v;
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    const auto tmp = std::filesystem::path{file}.concat(".tmp");
    {
        std::ofstream out{tmp, std::ios::binary | std::ios::trunc};
        if (!out) return std::unexpected(std::format("can't write {}", tmp.string()));
        out << all.dump(2) << '\n';
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) return std::unexpected(std::format("can't replace {}: {}", file.string(), ec.message()));
    return {};
}

std::vector<std::string> ListeningArgs(const Config& config) {
    std::string wake;
    for (const auto& w : config.wakeWords) wake += (wake.empty() ? "" : "|") + w;
    std::vector<std::string> a{"--wake-word", wake, "--silence-ms", std::to_string(config.silenceHangover.count()),
                               "--question-silence-ms", std::to_string(config.questionSilence.count())};
    if (!config.silero) a.emplace_back("--no-silero");
    else a.insert(a.end(), {"--silero-threshold", std::format("{:.2f}", config.sileroThreshold)});
    if (config.vadThreshold > 0.0f) a.insert(a.end(), {"--vad-threshold", std::format("{}", config.vadThreshold)});
    return a;
}

}  // namespace hc
