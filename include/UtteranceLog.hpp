#pragma once
// The last few things the microphone picked up, kept on this PC so you can
// hear what it heard, see what it made of each one, and turn any of them
// into a local audio regression test. Nothing here leaves the PC.

#include "Config.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hc {

/// One utterance: the WAV's name and what became of it.
struct UtteranceRecord {
    std::string name;          // e.g. 20261204-133334.123-007 (the WAV is name + ".wav")
    std::string time;          // ISO 8601, local time
    double seconds = 0;
    std::string state;         // what it was listening for: "wake", "question" or "rest of question"
    std::optional<bool> voice; // Silero's verdict (nullopt: not asked)
    std::optional<float> voiceScore;  // the highest Silero threshold it would have passed
    std::string heard;         // what whisper heard (the wake model's, while waiting for the wake word)
    bool woke = false;         // it took this as meant for it (the wake phrase, or while already awake)
    std::string question;      // the question it took from it ("" = none)
    bool kept = false;         // already saved as a local test case

    [[nodiscard]] nlohmann::json ToJson() const;
    static UtteranceRecord FromJson(const nlohmann::json& j);
};

/// A ring of the last `keep` utterances as 16 kHz WAVs, each with a .json
/// beside it saying what happened. The oldest go as new ones arrive.
class UtteranceLog {
public:
    UtteranceLog() = default;  // off
    UtteranceLog(std::filesystem::path dir, std::size_t keep);

    [[nodiscard]] bool Enabled() const { return keep_ > 0 && !dir_.empty(); }
    [[nodiscard]] const std::filesystem::path& Dir() const { return dir_; }

    /// Writes the WAV and returns its record, to fill in and Finish.
    std::optional<UtteranceRecord> Start(std::span<const float> pcm16k, std::string state);
    /// Writes the record beside its WAV and drops the oldest past `keep`.
    void Finish(const UtteranceRecord& record);

    /// Newest first.
    [[nodiscard]] std::vector<UtteranceRecord> Recent() const;
    /// The WAV for a name from Recent, or nullopt for anything else.
    [[nodiscard]] std::optional<std::filesystem::path> Wav(std::string_view name) const;

    /// Copies an utterance into casesDir as a test case that expects
    /// `questions` ([] = it must not wake), run with `args` (the listening
    /// settings it was recorded under), adding it to casesDir/cases.json.
    std::expected<std::string, std::string> KeepAsCase(std::string_view name, const std::vector<std::string>& questions,
                                                       const std::vector<std::string>& args,
                                                       const std::filesystem::path& casesDir);

private:
    void Prune();
    std::filesystem::path dir_;
    std::size_t keep_ = 0;
    unsigned sequence_ = 0;
    mutable std::mutex mutex_;
};

/// The log the config asks for: --utterance-dir (else <state dir>/utterances),
/// keeping --keep-utterances of them. Off in --listen-file runs.
UtteranceLog UtteranceLogFor(const Config& config);

/// Where your own audio test cases live: <state dir>/audio-tests, outside
/// the repo, so recordings of your voice never get committed.
std::filesystem::path LocalAudioCasesDir(const Config& config);

/// True for names UtteranceLog makes (digits, '-' and '.'), so a name from
/// the web page can't reach outside the folder.
bool ValidUtteranceName(std::string_view name);

}  // namespace hc
