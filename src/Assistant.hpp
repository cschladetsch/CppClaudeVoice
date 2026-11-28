#pragma once

#include "Audio.hpp"
#include "ChatBackend.hpp"
#include "Config.hpp"
#include "Segmenter.hpp"
#include "Stt.hpp"
#include "Tts.hpp"
#include "WakeWord.hpp"

#include <atomic>
#include <chrono>
#include <optional>
#include <string>

namespace hc {

/// The listen -> wake -> transcribe -> ask -> speak loop.
///
///   Idle ──"hey anthropic …question"──────────────▶ Answer
///     │                                             │
///     └─"hey anthropic"─▶ AwaitQuestion ─utterance──▶  │
///                         │ timeout                 ▼
///                         └──────────▶ Idle ◀── speak reply
class Assistant {
public:
    struct Ears {
        Microphone& mic;
        Transcriber& wake;
        Transcriber& stt;
    };

    /// ears may be omitted for text mode.
    Assistant(const Config& config, ChatBackend& llm, Speech& speech, std::optional<Ears> ears);

    /// Voice loop; runs until stop becomes true. Requires ears.
    void Run(const std::atomic<bool>& stop);

    /// Text-mode loop: reads questions from stdin.
    void RunText(const std::atomic<bool>& stop);

private:
    enum class State { Idle, AwaitQuestion };
    using Clock = std::chrono::steady_clock;

    void OnUtterance(std::span<const float> pcm);
    void Answer(const std::string& question);
    void Say(std::string_view text);
    void Cue(std::initializer_list<float> hz);
    void Resume(bool followUp);

    const Config& config_;
    ChatBackend& llm_;
    Speech& speech_;
    std::optional<Ears> ears_;
    Segmenter segmenter_;
    WakeWordMatcher matcher_;

    State state_ = State::Idle;
    Clock::time_point deadline_{};
    Clock::time_point lastExchange_{};
};

}  // namespace hc
