#include "Assistant.hpp"

#include <spdlog/spdlog.h>

#include <format>
#include <iostream>
#include <stdexcept>
#include <thread>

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

}  // namespace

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
      wakePrompt_(wake_.Prompt()) {}

void Assistant::Run(const std::atomic<bool>& stop) {
    if (!ears_) throw std::logic_error("Assistant::Run needs a microphone and transcribers");
    std::cout << std::format("Listening. Say \"{}\" followed by a question or command (Ctrl+C to quit).\n",
                             wake_.Primary().Display())
              << std::flush;
    auto lastLevelLog = Clock::now();
    while (!stop.load()) {
        if (Announce()) {
            ears_->mic.Flush();  // don't transcribe our own announcement
            segmenter_.Reset();
        }
        const auto pcm = ears_->mic.Read(std::chrono::milliseconds{100});
        for (auto& utterance : segmenter_.Push(pcm)) {
            OnUtterance(utterance);
            if (stop.load()) return;
        }
        if (state_ == State::AwaitQuestion && Clock::now() > deadline_ && !segmenter_.InSpeech()) {
            spdlog::info("no question heard, going back to sleep");
            if (config_.chime) Cue({660.0f, 440.0f});
            Resume(false);
        }
        if (config_.verbose && Clock::now() - lastLevelLog > std::chrono::seconds{5}) {
            lastLevelLog = Clock::now();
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

    if (state_ == State::AwaitQuestion) {
        auto text = ears_->stt.Transcribe(pcm);
        if (!text) {
            spdlog::error("{}", text.error());
            return;
        }
        spdlog::debug("question ({:.1f}s): '{}'", seconds, *text);
        if (text->empty()) return;  // noise; keep waiting until the deadline
        // People often repeat the wake phrase; strip it.
        const auto again = wake_.Find(*text);
        const std::string question = again ? again->remainder : *text;
        if (question.empty()) {
            deadline_ = Clock::now() + config_.commandTimeout;
            return;
        }
        Answer(question);
        return;
    }

    // Idle: is this the wake phrase?
    const auto head = pcm.first(std::min(pcm.size(), kWakeWindow));
    auto heard = ears_->wake.Transcribe(head, wakePrompt_);
    if (!heard) {
        spdlog::error("{}", heard.error());
        return;
    }
    spdlog::debug("heard ({:.1f}s): '{}'", seconds, *heard);
    const auto match = wake_.Find(*heard);
    if (!match) return;

    std::string question = match->remainder;
    const bool sameModel = &ears_->wake == &ears_->stt;
    if (pcm.size() > head.size() || (!sameModel && !question.empty())) {
        // The question continues past the wake window, or deserves the better model.
        auto full = ears_->stt.Transcribe(pcm, wakePrompt_);
        if (full) {
            spdlog::debug("full transcript: '{}'", *full);
            const auto m = wake_.Find(*full);
            question = m ? m->remainder : *full;
        }
    }

    if (question.empty()) {
        std::cout << "[listening...]\n" << std::flush;
        Acknowledge();
        ears_->mic.Flush();
        segmenter_.Reset();
        state_ = State::AwaitQuestion;
        deadline_ = Clock::now() + config_.commandTimeout;
        return;
    }
    Answer(question);
}

void Assistant::Answer(const std::string& question) {
    std::cout << "You: " << question << '\n' << std::flush;

    if (IsResetCommand(question)) {
        llm_.Reset();
        Say("Okay, starting a new conversation.");
        Resume(false);
        return;
    }
    if (config_.skills) {
        if (auto said = skills_.Handle(question)) {
            std::cout << wake_.Primary().Name() << ": " << *said << '\n' << std::flush;
            Say(*said);
            Resume(config_.followUp);
            return;
        }
    }
    if (lastExchange_ != Clock::time_point{} && Clock::now() - lastExchange_ > config_.conversationTimeout) {
        spdlog::info("conversation idle for over {} minutes, starting fresh", config_.conversationTimeout.count());
        llm_.Reset();
    }

    auto reply = llm_.Ask(question);
    lastExchange_ = Clock::now();
    if (!reply) {
        spdlog::error("{}", reply.error());
        Say(std::format("Sorry, I couldn't reach {}.", llm_.Name()));
        Resume(false);
        return;
    }
    std::cout << llm_.Name() << ": " << reply->text << '\n' << std::flush;
    Say(reply->text);
    Resume(config_.followUp);
}

void Assistant::Say(std::string_view text) {
    std::scoped_lock lock{speakMutex_};
    if (auto ok = speech_.Say(text); !ok) spdlog::error("speech: {}", ok.error());
}

bool Assistant::Announce() {
    if (!config_.skills) return false;
    const auto lines = skills_.Poll();
    for (const auto& line : lines) {
        std::cout << '\n' << wake_.Primary().Name() << ": " << line << '\n' << std::flush;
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
    // Discard anything the mic captured while we were thinking or talking,
    // including our own voice.
    ears_->mic.Flush();
    segmenter_.Reset();
    if (followUp) {
        state_ = State::AwaitQuestion;
        deadline_ = Clock::now() + config_.commandTimeout;
        if (config_.chime) Cue({440.0f, 660.0f});
    } else {
        state_ = State::Idle;
    }
}

}  // namespace hc
