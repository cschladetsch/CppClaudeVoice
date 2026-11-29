#pragma once

#include "Audio.hpp"
#include "Stt.hpp"
#include "WakeWord.hpp"

#include <chrono>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace hc {

/// Listens for the wake phrase while the assistant is talking, so you can
/// interrupt it ("Hey Computer, stop" or "Hey Computer, what about
/// tomorrow?"). There's no echo cancellation, so the microphone also hears
/// the assistant's own voice; it doesn't wait for silence, then, but
/// transcribes a sliding window of recent audio every `step` and looks for
/// the wake phrase in it, which the assistant's replies don't contain.
class BargeInListener {
public:
    struct Options {
        std::chrono::milliseconds window{3000};  // audio transcribed each time
        std::chrono::milliseconds step{750};     // how often
        float threshold = 0.006f;                // ignore steps quieter than this RMS
    };
    struct Heard {
        std::vector<float> pcm;  // the window the wake phrase was heard in
        std::string question;    // what followed it there (may be cut off)
    };

    BargeInListener(AudioSource& mic, SpeechToText& wake, const WakePhrases& phrases, std::string prompt,
                    Options options);

    /// Reads the microphone until the wake phrase is heard, stop is
    /// requested, or a recorded source runs out.
    std::optional<Heard> Listen(std::stop_token stop);

private:
    AudioSource& mic_;
    SpeechToText& wake_;
    const WakePhrases& phrases_;
    std::string prompt_;
    Options options_;
};

}  // namespace hc
