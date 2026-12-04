#pragma once

#include "Audio.hpp"
#include "BargeIn.hpp"
#include "ChatBackend.hpp"
#include "Config.hpp"
#include "Segmenter.hpp"
#include "Acknowledger.hpp"
#include "Skill.hpp"
#include "SkillRouter.hpp"
#include "Stt.hpp"
#include "Tts.hpp"
#include "UtteranceLog.hpp"
#include "WakeWord.hpp"

#include <atomic>
#include <chrono>
#include <deque>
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
///
/// After a reply it keeps listening for --follow-up-seconds (AwaitQuestion
/// again, no wake word needed), so a conversation carries on: "and
/// tomorrow?", "why?". "Thanks" or silence ends the window. Every question,
/// spoken, typed or from the web page, joins one conversation: the LLM is
/// sent the recent exchanges (skill answers included) until "new
/// conversation" or --conversation-timeout minutes of quiet.
class Assistant {
public:
    using Clock = std::chrono::steady_clock;

    struct Ears {
        AudioSource& mic;
        SpeechToText& wake;
        SpeechToText& stt;
        std::function<Clock::time_point()> now = {};  // default: Clock::now (tests pass a fake)
        /// Checked before whisper hears an utterance; null hears everything.
        VoiceDetector* vad = nullptr;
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

    /// Picks skills for a request no skill understood (SkillRouter): the
    /// calls to make in order, empty for "a question for the LLM", or
    /// nullopt when it can't (then the Refiner runs).
    using RouteFn = std::function<std::optional<std::vector<SkillCall>>(std::string_view heard)>;
    void SetRouter(RouteFn route) { route_ = std::move(route); }

    /// Something that happened, for the web page: "you" (a question, source
    /// voice/text/web), "understood" (the tidied or merged request), "reply"
    /// (source skill/llm/reset/error), "announce" (a timer, a finished
    /// picture), "stopped", and "state" (text thinking/speaking/ready).
    struct Event {
        std::string type{};
        std::string text{};
        std::string source{};
        std::string who{};  // "Computer", "DeepSeek"
    };
    /// Called from whichever thread the event happens on.
    using EventFn = std::function<void(const Event&)>;
    void SetEventSink(EventFn sink);

    /// How a request was answered.
    struct Response {
        enum class Kind { Stop, Reset, Skill, Llm, Error };
        Kind kind = Kind::Skill;
        std::string text{};        // what to say (may hold [[lang:...]] voice markup)
        std::string understoodAs{};  // the tidied or follow-up request, if it changed
        bool streamed = false;       // text already went to onText as it was written
    };
    /// Routes a request: routines, skills, follow-ups, the tidy-up model,
    /// then the LLM. Thread-safe; speaks nothing. With onText, an LLM reply
    /// is handed over as it is written (Response::streamed).
    Response Respond(const std::string& question, const TextSink& onText = {});
    /// A request from the web page: reported like a spoken one, and spoken
    /// on this PC too if `speak`. A leading wake phrase is ignored.
    Response Ask(std::string_view text, bool speak);
    /// Says text on this PC (no barge-in).
    void Speak(std::string_view text);
    void StopSpeaking();
    void NewConversation();
    /// Stops listening (the tray's or the page's "mute"): what the microphone
    /// hears is dropped; timers still go off. Thread-safe.
    /// Training: each attempt (wake word, command or not) is reported as a
    /// "trained" event holding its UtteranceRecord as JSON, and nothing is
    /// acted on or answered. Needs the utterance log.
    void SetTraining(bool on);
    [[nodiscard]] bool Training() const { return training_.load(); }

    void SetMuted(bool muted);
    [[nodiscard]] bool Muted() const { return muted_.load(); }
    /// No microphone or console: just announce timers until stop (--web-only).
    void RunServer(const std::atomic<bool>& stop);
    /// The name replies are shown under ("Computer", "DeepSeek").
    [[nodiscard]] std::string Speaker(const Response& r) const;

    /// How long one exchange took, stage by stage (milliseconds; -1 = didn't happen).
    struct Timing {
        std::chrono::system_clock::time_point at{};
        std::string request{};
        std::string route{};    // skill, llm, reset, error, stop
        long long heardMs = -1;     // whisper: wake phrase and question
        long long answerMs = -1;    // to the skill's reply or the LLM's first words
        long long speakingMs = -1;  // to the first sound
        long long totalMs = -1;     // to the end of the reply
    };
    struct Health {
        bool voice = false;            // listening to a microphone or recording
        bool voiceDetector = false;    // Silero on
        bool muted = false;
        std::size_t skippedNoise = 0;  // sounds the voice detector turned away
        std::vector<Timing> recent;    // newest last
    };
    [[nodiscard]] Health GetHealth() const;
    static std::string_view KindName(Response::Kind kind);

    /// The recent utterances kept on this PC (off in tests and --listen-file).
    UtteranceLog& Utterances() { return utterances_; }

private:
    enum class State { Idle, AwaitQuestion, Continue };

    /// A routine's replies joined up, or nullopt if request isn't a routine.
    std::optional<std::string> RunRoutine(const std::string& request);

    void OnUtterance(std::span<const float> pcm);
    void Answer(const std::string& question);
    /// Forgets the conversation (the LLM's history and the last skill request).
    void ResetConversation();
    /// Notes an answered exchange: the LLM is told about skill answers so a
    /// later question can refer to them. Call with answerMutex_ held.
    void Exchanged(const std::string& request, std::string_view reply, bool byLlm);
    /// Prints a response to the console and emits its events.
    void Report(const Response& r);
    void Emit(Event event) const;
    void Say(std::string_view text);
    /// Speaks what produce writes, as it writes it; with barge-in.
    void SayStreamed(const std::function<void(SpeechFeed&)>& produce, const std::function<void()>& onFirstSound = {});
    /// Answers question, speaking an LLM reply as it streams in.
    Response RespondAloud(const std::string& question, bool bargeIn);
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
    std::mutex answerMutex_;  // Respond: the voice loop and the web page may ask at once
    mutable std::mutex eventsMutex_;  // the sink is swapped while other threads emit
    EventFn events_;

    State state_ = State::Idle;
    Clock::time_point deadline_{};
    std::optional<Clock::time_point> lastExchange_;  // the conversation's last answer
    bool followUpWindow_ = false;  // AwaitQuestion after a reply rather than after the wake word
    std::vector<float> pending_;   // Continue: the speech so far (wake phrase + question)
    std::string pendingQuestion_;  // and what it was heard as
    Clock::time_point nextPeek_{};  // Continue: next check for real words under steady noise
    std::optional<BargeInListener::Heard> bargedIn_;  // set when the last Say was interrupted
    std::atomic<std::size_t> skippedNoise_{0};
    std::atomic<bool> muted_{false};
    UtteranceLog utterances_;     // the last few things it heard, kept on this PC
    std::atomic<bool> training_{false};
    std::optional<UtteranceRecord> lastRecord_;  // the newest one, for training
    void Trained(UtteranceRecord record);
    long long heardMs_ = -1;      // whisper time for the utterance being answered
    void Record(Timing t);
    mutable std::mutex timingsMutex_;
    std::deque<Timing> timings_;         // utterances the voice detector turned away
    RefineFn refine_;
    RouteFn route_;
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
