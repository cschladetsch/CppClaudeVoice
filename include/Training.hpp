#pragma once
// Training mode: you say what the page asks (the wake word alone, commands,
// things that aren't for it), each clip is kept as a local test case, and
// the results suggest listening settings for your voice and room.

#include "Config.hpp"
#include "UtteranceLog.hpp"

#include <nlohmann/json.hpp>

#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hc {

/// One prompt of a training session and the clip that answered it.
struct TrainingClip {
    enum class Expect { Wake, Command, Ignore };
    Expect expect = Expect::Command;
    std::string text;  // what you were asked to say ("computer, what time is it")
    UtteranceRecord record;
};

/// What a session asks you to say, in order.
struct TrainingPrompt {
    TrainingClip::Expect expect;
    std::string text;
};
std::vector<TrainingPrompt> TrainingPrompts(const Config& config);
std::string_view ExpectName(TrainingClip::Expect e);
std::optional<TrainingClip::Expect> ExpectFromName(std::string_view name);

/// What it should have heard, as an audio test case's "questions":
/// the command without its wake word, or nothing.
std::vector<std::string> ExpectedQuestions(const TrainingClip& clip, const Config& config);

/// Did it do what the prompt wanted?
bool ClipRight(const TrainingClip& clip, const Config& config);

struct Tuning {
    int right = 0, total = 0;
    std::optional<float> sileroThreshold;      // lower, if it missed your voice
    std::optional<int> questionSilenceMs;      // longer, if it cut you off
    std::vector<std::string> wakeWords;        // the whole new list, if it should also hear these
    std::vector<std::string> notes;            // what it found, in plain words
    [[nodiscard]] nlohmann::json ToJson() const;
    /// The hey-computer.json keys to change (empty when nothing should).
    [[nodiscard]] nlohmann::json Changes() const;
};

/// Suggests settings from a session's clips; `noise` (recent clips Silero
/// turned away) keeps a lowered voice threshold above the room's noise.
Tuning TuneListening(std::span<const TrainingClip> clips, const Config& config,
                     std::span<const UtteranceRecord> noise = {});

/// Writes `changes` into the settings file (creating it), keeping its other keys.
std::expected<void, std::string> ApplySettings(const std::filesystem::path& file, const nlohmann::json& changes);

/// The listening options a clip was recorded under, for its test case.
std::vector<std::string> ListeningArgs(const Config& config);

/// The words of s, lower case, without punctuation.
std::vector<std::string> SpokenWords(std::string_view s);

}  // namespace hc
