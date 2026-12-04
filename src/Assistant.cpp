#include "Assistant.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <ranges>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace hc {
namespace {

// Only the first couple of seconds need checking for the wake phrase; this
// keeps the always-on path cheap when people talk nearby.
constexpr std::size_t kWakeWindow = kCaptureRate * 5 / 2;

SegmenterConfig MakeSegmenterConfig(const Config& c) {
    SegmenterConfig s;
    s.sampleRate = kCaptureRate;
    s.hangover = c.silenceHangover;
    s.maxUtterance = std::chrono::duration_cast<std::chrono::milliseconds>(c.maxUtterance);
    s.fixedThreshold = c.vadThreshold;
    return s;
}

constexpr std::chrono::minutes kFollowUpWindow{5};
constexpr std::chrono::seconds kContinuePeek{2};

/// Removes words[i..j) from a space-joined phrase list, by index.
std::string Join(const std::vector<std::string>& words) {
    std::string out;
    for (const auto& w : words) {
        if (w.empty()) continue;
        if (!out.empty()) out.push_back(' ');
        out += w;
    }
    return out;
}

bool IsDayWord(std::string_view w) {
    return OneOf(w, {"today", "tomorrow", "tonight", "weekend", "monday", "tuesday", "wednesday", "thursday", "friday",
                     "saturday", "sunday", "morning", "afternoon", "evening"});
}

}  // namespace

std::optional<std::string> MergeFollowUp(std::string_view previous, std::string_view followUp) {
    std::string tail = NormalizeText(followUp);  // not NormalizeRequest: it drops a leading "and"
    for (std::string_view filler : {"um ", "uh ", "ok ", "okay ", "so ", "well "}) StripPrefix(tail, filler);
    StripSuffix(tail, " please");
    while (!tail.empty() && (tail.back() == '?' || tail.back() == '.')) tail.pop_back();
    static constexpr std::string_view kLeads[]{"and what about ", "and how about ", "and what's it like ",
                                               "what about ",     "how about ",     "and "};
    bool lead = false;
    for (auto l : kLeads) {
        if (StripPrefix(tail, l)) {
            lead = true;
            break;
        }
    }
    if (!lead || tail.empty() || previous.empty()) return std::nullopt;
    auto prev = SplitWords(NormalizeRequest(previous));
    const auto add = SplitWords(tail);
    if (add.size() > 6) return std::nullopt;  // a new question, not a follow-up

    const bool newDay = std::ranges::any_of(add, [](const std::string& w) { return IsDayWord(w); });
    const bool newPlace = !add.empty() && OneOf(add.front(), {"in", "for", "at"});
    if (newDay) {
        for (std::size_t i = 0; i < prev.size(); ++i) {
            if (!IsDayWord(prev[i])) continue;
            prev[i].clear();
            if (i > 0 && OneOf(prev[i - 1], {"on", "this", "the", "for"})) prev[i - 1].clear();
        }
    }
    if (newPlace) {
        // Drop the old place: from the last "in"/"for"/"at" up to a day word or the end.
        for (std::size_t i = prev.size(); i-- > 0;) {
            if (!OneOf(prev[i], {"in", "for", "at"})) continue;
            for (std::size_t j = i; j < prev.size() && !IsDayWord(prev[j]); ++j) prev[j].clear();
            break;
        }
    }
    std::string merged = Join(prev);
    if (merged.empty()) return std::nullopt;
    return merged + " " + tail;
}

std::vector<std::string> RoutineSteps(const Config& config, std::string_view request) {
    std::string n = NormalizeRequest(request);
    while (!n.empty() && (n.back() == '!' || n.back() == '.')) n.pop_back();
    StripSuffix(n, " computer");
    for (const auto& [name, steps] : SettingsUnder(config, "routines")) {
        if (NormalizeRequest(name) != n) continue;
        std::vector<std::string> out;
        for (auto part : steps | std::views::split('|')) {
            std::string step{part.begin(), part.end()};
            if (step.find_first_not_of(' ') != std::string::npos) out.push_back(step);
        }
        return out;
    }
    const bool calendar = !Setting(config, "google.refresh-token").empty() || !Setting(config, "calendar.ics-url").empty();
    if (OneOf(n, {"good morning", "morning", "morning briefing", "my briefing", "daily briefing", "brief me"})) {
        std::vector<std::string> out{"what time is it", "what's the weather today"};
        if (calendar) out.push_back("what's on my calendar today");
        out.push_back("what's the news");
        return out;
    }
    if (OneOf(n, {"good night", "goodnight", "night night"})) {
        std::vector<std::string> out;
        if (calendar) out.push_back("what's on my calendar tomorrow");
        out.push_back("what's the weather tomorrow");
        return out;
    }
    return {};
}

Assistant::Assistant(const Config& config, ChatBackend& llm, SkillSet& skills, Speech& speech,
                     std::optional<Ears> ears)
    : config_(config),
      llm_(llm),
      skills_(skills),
      speech_(speech),
      ears_(ears),
      segmenter_(MakeSegmenterConfig(config)),
      wake_(config.wakeWords),
      acks_(config.acknowledgements),
      wakePrompt_(wake_.Prompt()),
      utterances_(UtteranceLogFor(config)) {}

void Assistant::Run(const std::atomic<bool>& stop) {
    if (!ears_) throw std::logic_error("Assistant::Run needs a microphone and transcribers");
    std::cout << std::format("Listening. Say \"{}\" followed by a question or command (Ctrl+C to quit).\n",
                             wake_.Primary().Display())
              << std::flush;
    if (!config_.readyPhrase.empty()) {
        std::cout << wake_.Primary().Name() << ": " << config_.readyPhrase << '\n' << std::flush;
        {
            std::scoped_lock lock{speakMutex_};
            Emit({.type = "state", .text = "speaking"});
            if (auto ok = speech_.Say(config_.readyPhrase); !ok) spdlog::warn("speech: {}", ok.error());
        }
        ears_->mic.Flush();  // don't transcribe our own voice
        segmenter_.Reset();
    }
    Enter(State::Idle);
    auto lastLevelLog = Now();
    while (!stop.load()) {
        if (state_ == State::Idle) {
            if (Announce()) {
                if (bargedIn_) {
                    OnBargeIn();
                } else {
                    ears_->mic.Flush();  // don't transcribe our own announcement
                    segmenter_.Reset();
                }
            }
            if (ears_->mic.Finished() && !segmenter_.InSpeech()) return;
        }
        const auto pcm = ears_->mic.Read(std::chrono::milliseconds{100});
        if (muted_.load()) {
            if (segmenter_.InSpeech() || state_ != State::Idle) {
                segmenter_.Reset();
                pending_.clear();
                pendingQuestion_.clear();
                Enter(State::Idle);
            }
            continue;
        }
        for (auto& utterance : segmenter_.Push(pcm)) {
            OnUtterance(utterance);
            if (stop.load()) return;
        }
        if (Now() > deadline_ && !segmenter_.InSpeech()) {
            if (state_ == State::AwaitQuestion) {
                spdlog::info(followUpWindow_ ? "no follow-up, going back to sleep" : "no question heard, going back to sleep");
                if (config_.chime) Cue({660.0f, 440.0f});
                Resume(false);
            } else if (state_ == State::Continue) {
                // They stopped talking: the question was all in the first utterance.
                pending_.clear();
                Answer(std::exchange(pendingQuestion_, {}));
            }
        } else if (state_ == State::Continue && segmenter_.InSpeech() && Now() > nextPeek_) {
            // Steady noise (a fan, music) can hold the energy VAD "in speech"
            // for up to --max-utterance, so the finished question sat waiting.
            // Every couple of seconds past the pause, check whether any words
            // are actually being said; if not, answer now.
            nextPeek_ = Now() + kContinuePeek;
            auto peek = ears_->stt.Transcribe(segmenter_.Current(), wakePrompt_);
            if (peek && IsSilenceHallucination(*peek)) {
                spdlog::debug("only noise after the question ('{}'), answering", *peek);
                segmenter_.Reset();
                pending_.clear();
                Answer(std::exchange(pendingQuestion_, {}));
            }
        }
        if (config_.verbose && Now() - lastLevelLog > std::chrono::seconds{5}) {
            lastLevelLog = Now();
            spdlog::debug("noise floor {:.4f}, threshold {:.4f}", segmenter_.NoiseFloor(), segmenter_.Threshold());
        }
    }
}

void Assistant::RunText(const std::atomic<bool>& stop) {
    std::cout << "Text mode. Type a question and press Enter (empty line or Ctrl+D to quit).\n";
    // Timers must go off while we sit in getline.
    std::jthread announcer([this, &stop](std::stop_token st) {
        while (!st.stop_requested() && !stop.load()) {
            Announce();
            std::this_thread::sleep_for(std::chrono::milliseconds{250});
        }
    });
    std::string line;
    while (!stop.load() && (std::cout << "> " << std::flush, std::getline(std::cin, line)) && !line.empty()) {
        // Typing the wake phrase works like saying it.
        if (const auto m = wake_.Find(line)) {
            if (m->remainder.empty()) {
                Acknowledge();
                continue;
            }
            Answer(m->remainder);
            continue;
        }
        Answer(line);
    }
}

void Assistant::OnUtterance(std::span<const float> pcm) {
    const double seconds = static_cast<double>(pcm.size()) / kCaptureRate;
    // Keep it, with what became of it, for the Sounds panel and local tests.
    auto record = utterances_.Start(pcm, state_ == State::Idle            ? "wake"
                                         : state_ == State::AwaitQuestion ? "question"
                                                                          : "rest of question");
    bool outcome = false;  // training: this clip settles the attempt (it didn't wake, or woke alone)
    struct Finish {
        Assistant& self;
        std::optional<UtteranceRecord>& r;
        bool& outcome;
        ~Finish() {
            if (!r) return;
            self.utterances_.Finish(*r);
            self.lastRecord_ = *r;
            self.Emit({.type = "utterance", .text = r->name});  // the Sounds panel follows these
            if (outcome && self.training_) self.Trained(*r);
        }
    } finish{*this, record, outcome};

    if (state_ == State::Continue) {
        // More speech after a pause: it's the rest of the question.
        spdlog::debug("question continues ({:.1f}s)", seconds);
        pending_.insert(pending_.end(), pcm.begin(), pcm.end());
        const std::string all = Question(pending_);
        if (record) {
            record->question = all.empty() ? pendingQuestion_ : all;
            record->woke = true;
        }
        if (training_ && lastRecord_) {
            // The wake phrase and the rest, as one clip, so it makes one test case.
            if (auto whole = utterances_.Start(pending_, "training")) {
                auto merged = *lastRecord_;
                merged.name = whole->name;
                merged.time = whole->time;
                merged.seconds = whole->seconds;
                merged.state = "training";
                utterances_.Finish(merged);
                lastRecord_ = merged;
            }
        }
        pending_.clear();
        Answer(all.empty() ? std::exchange(pendingQuestion_, {}) : all);
        pendingQuestion_.clear();
        return;
    }

    // Noise, music without singing, a door: not worth asking whisper about.
    // (A question already under way is never cut short, though.)
    if (ears_->vad) {
        auto voiced = ears_->vad->HasSpeech(pcm);
        if (record && voiced) {
            record->voice = *voiced;
            record->voiceScore = ears_->vad->LastScore();
        }
        if (voiced && !*voiced) {
            spdlog::debug("no voice in {:.1f}s of sound; ignored", seconds);
            ++skippedNoise_;
            outcome = state_ == State::Idle;
            return;
        } else if (!voiced) {
            spdlog::debug("voice detector: {}", voiced.error());
        }
    }

    if (state_ == State::AwaitQuestion) {
        const std::string question = Question(pcm);
        if (record) {
            record->heard = record->question = question;
            record->woke = !question.empty();  // already awake: a question is meant for it
        }
        spdlog::debug("{} ({:.1f}s): '{}'", followUpWindow_ ? "follow-up" : "question", seconds, question);
        if (question.empty()) {
            // Noise, or they said the wake phrase again: keep waiting.
            deadline_ = Now() + (followUpWindow_ ? config_.followUpTimeout : config_.commandTimeout);
            return;
        }
        if (IsSilenceHallucination(question) && record) {
            record->question.clear();
            record->woke = false;
        }
        if (followUpWindow_ && IsDismissal(question)) {
            spdlog::info("'{}': done for now", question);
            if (config_.chime) Cue({660.0f, 440.0f});
            Resume(false);
            return;
        }
        if (IsSilenceHallucination(question)) {
            // Whisper's "you" / "The" from near-silence: not a question.
            spdlog::debug("ignoring '{}' (silence)", question);
            deadline_ = Now() + (followUpWindow_ ? config_.followUpTimeout : config_.commandTimeout);
            return;
        }
        Answer(question);
        return;
    }

    // Idle: is this the wake phrase?
    const auto head = pcm.first(std::min(pcm.size(), kWakeWindow));
    const auto wakeStart = std::chrono::steady_clock::now();
    auto heard = ears_->wake.Transcribe(head, wakePrompt_);
    heardMs_ = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - wakeStart).count();
    if (!heard) {
        spdlog::error("{}", heard.error());
        outcome = true;
        return;
    }
    spdlog::debug("heard ({:.1f}s): '{}'", seconds, *heard);
    if (record) record->heard = *heard;
    const auto match = wake_.Find(*heard);
    if (!match) {
        outcome = true;
        return;
    }

    std::string question = match->remainder;
    const bool sameModel = &ears_->wake == &ears_->stt;
    if (pcm.size() > head.size() || (!sameModel && !question.empty())) {
        // The question continues past the wake window, or deserves the better model.
        question = Question(pcm);
    }
    if (record) {
        record->woke = true;
        record->question = question;
    }

    if (question.empty() && training_) {
        // The wake word alone: that's the whole attempt.
        if (config_.chime) Cue({440.0f, 660.0f});
        outcome = true;
        ears_->mic.Flush();
        segmenter_.Reset();
        return;
    }
    if (question.empty()) {
        std::cout << "[listening...]\n" << std::flush;
        Acknowledge();
        ears_->mic.Flush();
        segmenter_.Reset();
        Enter(State::AwaitQuestion);
        deadline_ = Now() + config_.commandTimeout;
        return;
    }
    // "Computer, what's the ... [pause]": give them a moment to finish.
    pending_.assign(pcm.begin(), pcm.end());
    pendingQuestion_ = question;
    Enter(State::Continue);
    deadline_ = Now() + std::max(config_.questionSilence - config_.silenceHangover, std::chrono::milliseconds{0});
    nextPeek_ = deadline_ + kContinuePeek;
}

std::string Assistant::Question(std::span<const float> pcm) {
    const auto start = std::chrono::steady_clock::now();
    auto text = ears_->stt.Transcribe(pcm, wakePrompt_);
    heardMs_ = std::max(heardMs_, 0LL) +
               std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    if (!text) {
        spdlog::error("{}", text.error());
        return {};
    }
    spdlog::debug("full transcript: '{}'", *text);
    // People often say the wake phrase again; strip it.
    const auto m = wake_.Find(*text);
    return m ? m->remainder : *text;
}

Assistant::Response Assistant::Respond(const std::string& question, const TextSink& onText) {
    std::scoped_lock lock{answerMutex_};
    using Kind = Response::Kind;

    if (IsStopCommand(question)) return {.kind = Kind::Stop};  // "Computer, stop" (usually after interrupting it)
    if (IsResetCommand(question)) {
        ResetConversation();
        return {.kind = Kind::Reset, .text = "Okay, starting a new conversation."};
    }
    const auto now = Now();
    if (lastExchange_ && now - *lastExchange_ > config_.conversationTimeout) {
        spdlog::info("conversation idle for over {} minutes, starting fresh", config_.conversationTimeout.count());
        ResetConversation();
    }
    const bool conversing = lastExchange_.has_value();

    auto trySkills = [&](const std::string& request) -> std::optional<std::string> {
        if (!config_.skills) return std::nullopt;
        if (auto routine = RunRoutine(request)) return routine;
        auto said = skills_.Handle(request);
        if (!said) return std::nullopt;
        lastSkillRequest_ = request;
        lastSkillAt_ = now;
        return said;
    };
    auto skillReply = [&](const std::string& request, std::string said, std::string understood) {
        Exchanged(request, said, false);
        return Response{.kind = Kind::Skill, .text = std::move(said), .understoodAs = std::move(understood)};
    };
    if (auto said = trySkills(question)) return skillReply(question, std::move(*said), {});

    // "and tomorrow?" right after a skill answered: ask that skill again with the change.
    if (config_.skills && !lastSkillRequest_.empty() && now - lastSkillAt_ < kFollowUpWindow) {
        if (auto merged = MergeFollowUp(lastSkillRequest_, question)) {
            if (auto said = skills_.Handle(*merged)) {
                lastSkillRequest_ = *merged;
                lastSkillAt_ = now;
                return skillReply(*merged, std::move(*said), *merged);
            }
        }
    }

    // No skill understood it as heard: the skill router picks skills, and
    // whatever is left passes through the input model (a second LLM) before
    // the chat model sees it. Not "why?" or "and what about Paris?"
    // mid-conversation, though: out of context the input model can only
    // guess, and the chat model has the context.
    std::string request = question;
    std::string understood;
    const bool outOfContext = conversing && LooksLikeFollowUp(question);
    if (route_ && config_.skills && !outOfContext) {
        if (auto calls = route_(question)) {
            std::string requests, replies;
            for (const auto& call : *calls) {
                auto said = skills_.HandleWith(call.skill, call.request);
                if (!said) said = trySkills(call.request);  // the model's words, any skill
                if (!said) {
                    spdlog::debug("'{}' ({}): no skill answered", call.request, call.skill);
                    continue;
                }
                lastSkillRequest_ = call.request;
                lastSkillAt_ = now;
                requests += (requests.empty() ? "" : "; ") + call.request;
                replies += (replies.empty() ? "" : " ") + *said;
            }
            if (!replies.empty()) return skillReply(requests, std::move(replies), requests);
        }
    }
    if (refine_ && !outOfContext) {
        if (auto tidy = refine_(question)) {
            request = std::move(*tidy);
            understood = request;
            if (IsStopCommand(request)) return {.kind = Kind::Stop, .understoodAs = understood};
            if (IsResetCommand(request)) {
                ResetConversation();
                return {.kind = Kind::Reset, .text = "Okay, starting a new conversation.", .understoodAs = understood};
            }
            if (auto said = trySkills(request)) return skillReply(request, std::move(*said), understood);
        }
    }

    bool streamed = false;
    TextSink sink;
    if (onText) {
        sink = [&](std::string_view delta) {
            streamed = true;
            return onText(delta);
        };
    }
    auto reply = onText ? llm_.AskStreaming(request, sink) : llm_.Ask(request);
    if (!reply) {
        spdlog::error("{}", reply.error());
        return {.kind = Kind::Error, .text = std::format("Sorry, I couldn't reach {}.", llm_.Name()), .understoodAs = understood};
    }
    Exchanged(request, reply->text, true);
    return {.kind = Kind::Llm, .text = std::move(reply->text), .understoodAs = understood, .streamed = streamed};
}

void Assistant::Exchanged(const std::string& request, std::string_view reply, bool byLlm) {
    lastExchange_ = Now();
    if (!byLlm) llm_.Remember(request, DisplayText(reply));
    spdlog::debug("conversation: {} exchanges", llm_.Turns());
}

void Assistant::ResetConversation() {
    llm_.Reset();
    lastSkillRequest_.clear();
    lastExchange_.reset();
}

std::string Assistant::Speaker(const Response& r) const {
    return r.kind == Response::Kind::Llm ? llm_.Name() : wake_.Primary().Name();
}

void Assistant::Report(const Response& r) {
    if (!r.understoodAs.empty()) {
        std::cout << "  (understood as: " << r.understoodAs << ")\n" << std::flush;
        Emit({.type = "understood", .text = r.understoodAs});
    }
    switch (r.kind) {
        case Response::Kind::Stop:
            spdlog::info("stopped");
            Emit({.type = "stopped"});
            return;
        case Response::Kind::Skill: Emit({.type = "reply", .text = DisplayText(r.text), .source = "skill", .who = Speaker(r)}); break;
        case Response::Kind::Llm: Emit({.type = "reply", .text = DisplayText(r.text), .source = "llm", .who = Speaker(r)}); break;
        case Response::Kind::Reset: Emit({.type = "reply", .text = r.text, .source = "reset", .who = Speaker(r)}); return;
        case Response::Kind::Error: Emit({.type = "reply", .text = r.text, .source = "error", .who = Speaker(r)}); return;
    }
    std::cout << Speaker(r) << ": " << DisplayText(r.text) << '\n' << std::flush;
}

void Assistant::Trained(UtteranceRecord record) {
    Emit({.type = "trained", .text = record.ToJson().dump()});
}

void Assistant::SetTraining(bool on) {
    training_ = on;
    spdlog::info(on ? "training: listening, answering nothing" : "training over");
}

void Assistant::Answer(const std::string& question) {
    if (training_ && ears_) {
        // Not acted on: only how it was heard matters.
        std::cout << "Heard (training): " << question << '\n' << std::flush;
        auto r = lastRecord_.value_or(UtteranceRecord{});
        r.woke = true;
        r.question = question;
        Trained(std::move(r));
        if (config_.chime) Cue({660.0f, 880.0f});
        Resume(false);
        return;
    }
    std::cout << "You: " << question << '\n' << std::flush;
    Emit({.type = "you", .text = question, .source = ears_ ? "voice" : "text"});
    Emit({.type = "state", .text = "thinking"});
    const Response r = RespondAloud(question, true);
    switch (r.kind) {
        case Response::Kind::Stop:
        case Response::Kind::Reset:
        case Response::Kind::Error: Resume(false); break;
        case Response::Kind::Skill:
        case Response::Kind::Llm: Resume(config_.followUp); break;
    }
    Emit({.type = "state", .text = "ready"});
}

Assistant::Response Assistant::RespondAloud(const std::string& question, bool bargeIn) {
    // The answer is spoken while it is being worked out: an LLM reply starts
    // playing at its first sentence instead of after the last.
    using SteadyClock = std::chrono::steady_clock;
    const auto start = SteadyClock::now();
    auto since = [start] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(SteadyClock::now() - start).count();
    };
    Timing timing{.at = std::chrono::system_clock::now(), .request = question, .heardMs = std::exchange(heardMs_, -1)};
    Response r;
    bool speaking = false;
    auto produce = [&](SpeechFeed& feed) {
        r = Respond(question, [&](std::string_view delta) {
            if (!speaking) {
                speaking = true;
                timing.answerMs = since();
                Emit({.type = "state", .text = "speaking"});
            }
            Emit({.type = "partial", .text = DisplayText(delta), .source = "llm", .who = llm_.Name()});
            return feed.Add(delta);
        });
        if (r.kind == Response::Kind::Stop) {
            Report(r);
            return;
        }
        if (!r.streamed) {
            timing.answerMs = since();
            Report(r);
            Emit({.type = "state", .text = "speaking"});
            feed.AddWhole(r.text);
        }
    };
    auto sounded = [&] { timing.speakingMs = since(); };
    if (bargeIn) {
        SayStreamed(produce, sounded);
    } else {
        std::scoped_lock lock{speakMutex_};
        if (auto ok = speech_.SayStreamed(produce, sounded); !ok) spdlog::error("speech: {}", ok.error());
    }
    if (r.streamed) Report(r);  // the console shows it once it's complete
    timing.totalMs = since();
    timing.route = KindName(r.kind);
    Record(std::move(timing));
    return r;
}

std::string_view Assistant::KindName(Response::Kind kind) {
    switch (kind) {
        case Response::Kind::Stop: return "stop";
        case Response::Kind::Reset: return "reset";
        case Response::Kind::Skill: return "skill";
        case Response::Kind::Llm: return "llm";
        case Response::Kind::Error: return "error";
    }
    return "?";
}

void Assistant::Record(Timing t) {
    auto ms = [](long long v) { return v < 0 ? std::string{"-"} : std::format("{} ms", v); };
    spdlog::info("timing ({}): heard {}, answered {}, speaking {}, done {}", t.route, ms(t.heardMs), ms(t.answerMs),
                 ms(t.speakingMs), ms(t.totalMs));
    std::scoped_lock lock{timingsMutex_};
    timings_.push_back(std::move(t));
    while (timings_.size() > 20) timings_.pop_front();
}

Assistant::Health Assistant::GetHealth() const {
    Health h{.voice = ears_.has_value(),
             .voiceDetector = ears_ && ears_->vad != nullptr,
             .muted = muted_.load(),
             .skippedNoise = skippedNoise_.load(),
             .recent = {}};
    std::scoped_lock lock{timingsMutex_};
    h.recent.assign(timings_.begin(), timings_.end());
    return h;
}

Assistant::Response Assistant::Ask(std::string_view text, bool speak) {
    std::string question{text};
    if (const auto m = wake_.Find(question)) question = m->remainder;  // "Computer, ..." typed in full
    Emit({.type = "you", .text = question, .source = "web"});
    Emit({.type = "state", .text = "thinking"});
    if (question.empty()) {
        Response r{.kind = Response::Kind::Skill, .text = "Yes?"};
        Report(r);
        if (speak) Speak(r.text);
        Emit({.type = "state", .text = "ready"});
        return r;
    }
    Response r;
    if (speak) {
        r = RespondAloud(question, false);  // no barge-in: the listening loop may be using the microphone
    } else {
        r = Respond(question, [&](std::string_view delta) {
            Emit({.type = "partial", .text = DisplayText(delta), .source = "llm", .who = llm_.Name()});
            return true;
        });
        Report(r);
    }
    if (r.kind == Response::Kind::Stop) speech_.Interrupt();
    Emit({.type = "state", .text = "ready"});
    return r;
}

void Assistant::Speak(std::string_view text) {
    // From the web page: no barge-in, since the listening loop may be using the microphone.
    std::scoped_lock lock{speakMutex_};
    Emit({.type = "state", .text = "speaking"});
    if (auto ok = speech_.Say(text); !ok) spdlog::error("speech: {}", ok.error());
}

void Assistant::StopSpeaking() { speech_.Interrupt(); }

void Assistant::SetMuted(bool muted) {
    if (muted_.exchange(muted) == muted) return;
    spdlog::info(muted ? "microphone muted" : "listening again");
    Emit({.type = "muted", .text = muted ? "on" : "off"});
}

void Assistant::NewConversation() {
    std::scoped_lock lock{answerMutex_};
    ResetConversation();
}

void Assistant::SetEventSink(EventFn sink) {
    std::scoped_lock lock{eventsMutex_};
    events_ = std::move(sink);
}

void Assistant::Emit(Event event) const {
    std::scoped_lock lock{eventsMutex_};  // the sink only queues, so holding this is cheap
    if (events_) events_(event);
}

void Assistant::RunServer(const std::atomic<bool>& stop) {
    std::cout << "Serving the web page only (no microphone or console input). Ctrl+C to quit.\n" << std::flush;
    while (!stop.load()) {
        Announce();
        std::this_thread::sleep_for(std::chrono::milliseconds{250});
    }
}

std::optional<std::string> Assistant::RunRoutine(const std::string& request) {
    const auto steps = RoutineSteps(config_, request);
    if (steps.empty()) return std::nullopt;
    std::string out;
    std::string greeting = NormalizeRequest(request);
    StripSuffix(greeting, " computer");
    if (greeting.starts_with("good ")) {
        greeting[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(greeting[0])));
        out = greeting + ".";
    }
    for (const auto& step : steps) {
        auto said = skills_.Handle(step);
        if (!said || said->empty()) {
            spdlog::debug("routine step '{}': no skill answered", step);
            continue;
        }
        if (!out.empty()) out.push_back(' ');
        out += *said;
    }
    return out.empty() ? std::optional<std::string>{"I couldn't do any of that routine just now."} : out;
}

void Assistant::Say(std::string_view text) {
    Emit({.type = "state", .text = "speaking"});
    SayStreamed([text](SpeechFeed& feed) { feed.AddWhole(text); });
}

void Assistant::SayStreamed(const std::function<void(SpeechFeed&)>& produce, const std::function<void()>& onFirstSound) {
    std::scoped_lock lock{speakMutex_};
    if (!ears_ || !config_.bargeIn) {
        if (auto ok = speech_.SayStreamed(produce, onFirstSound); !ok) spdlog::error("speech: {}", ok.error());
        return;
    }
    std::optional<BargeInListener::Heard> heard;
    {
        // The main loop is blocked here, so the watcher has the microphone to itself.
        std::jthread watcher([&](std::stop_token stop) {
            BargeInListener listener{ears_->mic, ears_->wake, wake_, wakePrompt_,
                                     {.window = std::chrono::milliseconds{3000},
                                      .step = std::chrono::milliseconds{750},
                                      .threshold = segmenter_.Threshold()}};
            heard = listener.Listen(stop);
            if (heard) speech_.Interrupt();
        });
        if (auto ok = speech_.SayStreamed(produce, onFirstSound); !ok) spdlog::error("speech: {}", ok.error());
    }  // stops and joins the watcher
    if (heard) {
        spdlog::info("interrupted");
        bargedIn_ = std::move(heard);
    }
}

bool Assistant::Announce() {
    if (!config_.skills) return false;
    const auto lines = skills_.Poll();
    for (const auto& line : lines) {
        std::cout << '\n' << wake_.Primary().Name() << ": " << DisplayText(line) << '\n' << std::flush;
        Emit({.type = "announce", .text = DisplayText(line), .who = wake_.Primary().Name()});
        if (ears_) Cue({880.0f, 660.0f, 880.0f});
        Say(line);
    }
    return !lines.empty();
}

void Assistant::Acknowledge() {
    if (config_.chime) Cue({440.0f, 660.0f});
    if (const std::string ack = acks_.Next(); !ack.empty()) {
        std::cout << wake_.Primary().Name() << ": " << ack << '\n' << std::flush;
        std::scoped_lock lock{speakMutex_};
        if (auto ok = speech_.SayPrepared(ack); !ok) spdlog::warn("speech: {}", ok.error());
    }
}

void Assistant::Cue(std::initializer_list<float> hz) {
    const auto tone = speaker::Chime(hz, std::chrono::milliseconds{90}, 24000);
    if (auto ok = speaker::Play(tone, 24000); !ok) spdlog::warn("{}", ok.error());
}

void Assistant::Resume(bool followUp) {
    if (!ears_) return;  // text mode
    if (bargedIn_) {
        OnBargeIn();
        return;
    }
    // Discard anything the mic captured while we were thinking or talking,
    // including our own voice.
    ears_->mic.Flush();
    segmenter_.Reset();
    if (followUp) {
        // Carry on without the wake word: "and tomorrow?".
        Enter(State::AwaitQuestion);
        followUpWindow_ = true;
        deadline_ = Now() + config_.followUpTimeout;
        std::cout << "[still listening...]\n" << std::flush;
        if (config_.chime) Cue({440.0f, 660.0f});
    } else {
        Enter(State::Idle);
    }
}

void Assistant::OnBargeIn() {
    const auto heard = std::exchange(bargedIn_, std::nullopt);
    std::cout << "[interrupted]\n" << std::flush;
    // No mic flush: they are still talking, and the rest of it is queued.
    segmenter_.Reset();
    const std::string question = heard->question.empty() ? std::string{} : Question(heard->pcm);
    if (question.empty()) {
        Enter(State::AwaitQuestion);
        deadline_ = Now() + config_.commandTimeout;
        if (config_.chime) Cue({440.0f, 660.0f});
        return;
    }
    pending_ = heard->pcm;
    pendingQuestion_ = question;
    Enter(State::Continue);
    deadline_ = Now() + config_.questionSilence;
}

void Assistant::Enter(State state) {
    state_ = state;
    followUpWindow_ = false;  // Resume sets it again for the window after a reply
    segmenter_.SetHangover(state == State::Idle ? config_.silenceHangover : config_.questionSilence);
}

Assistant::Clock::time_point Assistant::Now() const {
    return ears_ && ears_->now ? ears_->now() : Clock::now();
}

}  // namespace hc
