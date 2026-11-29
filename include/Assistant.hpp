#pragma once

#include "Audio.hpp"
#include "BargeIn.hpp"
#include "ChatBackend.hpp"
#include "Config.hpp"
#include "Segmenter.hpp"
#include "Acknowledger.hpp"
#include "Skill.hpp"
#include "Stt.hpp"
#include "Tts.hpp"
#include "WakeWord.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace hc {

/// The listen -> wake -> transcribe -> ask -> speak loop.
///
/// While it talks, "Computer …" interrupts the reply (BargeInListener)
/// and is handled like the start of a new question; "Computer, stop"
/// just stops.
///
///   Idle ──"computer …question"─▶ Continue ─quiet for question-silence─▶ Answer ──skill? ─▶ do it
///     │                                  └─more speech: append it ─────────▶ │  └─ else ──▶ LLM
///     └─"computer"─▶ AwaitQuestion ─utterance (question-silence)──────▶ │
///                         │ timeout                                          ▼
///                         └──────────▶ Idle ◀──────────────────────────── speak reply
///
/// The wake phrase is cut at the short --silence-ms so "Yes?" comes quickly;
/// a question is only over after the longer --question-silence-ms, so a pause
/// to think doesn't cut it off.
class Assistant {
public:
    using Clock = std::chrono::steady_clock;

    struct Ears {
        AudioSource& mic;
        SpeechToText& wake;
        SpeechToText& stt;
        std::function<Clock::time_point()> now = {};  // default: Clock::now (tests pass a fake)
    };

    /// ears may be omitted for text mode.
    Assistant(const Config& config, ChatBackend& llm, SkillSet& skills, Speech& speech, std::optional<Ears> ears);

    /// Voice loop; runs until stop becomes true or a recorded source ends. Requires ears.
    void Run(const std::atomic<bool>& stop);

    /// Text-mode loop: reads questions from stdin.
    void RunText(const std::atomic<bool>& stop);

    /// Tidies a request no skill understood before it is tried again and
    /// then asked of the LLM (Refiner); nullopt keeps the original.
    using RefineFn = std::function<std::optional<std::string>(std::string_view heard)>;
    void SetRefiner(RefineFn refine) { refine_ = std::move(refine); }

private:
    enum class State { Idle, AwaitQuestion, Continue };

    /// A routine's replies joined up, or nullopt if request isn't a routine.
    std::optional<std::string> RunRoutine(const std::string& request);

    void OnUtterance(std::span<const float> pcm);
    void Answer(const std::string& question);
    void Say(std::string_view text);
    void Cue(std::initializer_list<float> hz);
    /// The wake chime (if on) plus a short spoken "Yes?" so you know it heard.
    void Acknowledge();
    void Resume(bool followUp);
    /// After being interrupted mid-reply: listen to the rest of what they said.
    void OnBargeIn();
    void Enter(State state);
    [[nodiscard]] Clock::time_point Now() const;
    /// Transcribes heard speech with the full model and strips any wake phrase.
    std::string Question(std::span<const float> pcm);
    /// Speaks anything a skill wants to announce (timers). Returns true if it spoke.
    bool Announce();

    const Config& config_;
    ChatBackend& llm_;
    SkillSet& skills_;
    Speech& speech_;
    std::optional<Ears> ears_;
    Segmenter segmenter_;
    WakePhrases wake_;
    Acknowledger acks_;
    std::string wakePrompt_;  // whisper initial prompt, e.g. "Computer."
    std::mutex speakMutex_;

    State state_ = State::Idle;
    Clock::time_point deadline_{};
    Clock::time_point lastExchange_{};
    std::vector<float> pending_;   // Continue: the speech so far (wake phrase + question)
    std::string pendingQuestion_;  // and what it was heard as
    std::optional<BargeInListener::Heard> bargedIn_;  // set when the last Say was interrupted
    RefineFn refine_;
    std::string lastSkillRequest_;  // what a skill last answered, for "and tomorrow?"
    Clock::time_point lastSkillAt_{};
};

/// "and tomorrow?" after "what's the weather in Melbourne" ->
/// "what's the weather in melbourne tomorrow"; "what about in Paris?" swaps
/// the place. nullopt if followUp doesn't read as a follow-up ("and ...",
/// "what about ...", "how about ...").
std::optional<std::string> MergeFollowUp(std::string_view previous, std::string_view followUp);

/// The requests a routine phrase stands for ("good morning" -> the time,
/// the weather, today's calendar, the news), from "routines" in
/// hey-computer.json or the defaults; empty if it isn't a routine.
std::vector<std::string> RoutineSteps(const Config& config, std::string_view request);

}  // namespace hc
