#pragma once

#include "Audio.hpp"

#include <expected>
#include <memory>
#include <string>

namespace hc {

/// The default microphone with the PC's own speaker output cancelled out,
/// via the Windows Voice Capture DSP (CLSID_CWMAudioAEC, the echo canceller
/// Windows uses for calls). It cancels everything the default speaker plays,
/// our replies and any music or video, so speech can be heard over them.
/// 16 kHz mono, like Microphone. Windows only; elsewhere Open fails and the
/// plain microphone is used.
class EchoCancelledMicrophone final : public AudioSource {
public:
    static std::expected<std::unique_ptr<EchoCancelledMicrophone>, std::string> Open();
    ~EchoCancelledMicrophone() override;
    EchoCancelledMicrophone(const EchoCancelledMicrophone&) = delete;
    EchoCancelledMicrophone& operator=(const EchoCancelledMicrophone&) = delete;

    std::vector<float> Read(std::chrono::milliseconds timeout) override;
    void Flush() override;

    struct Impl;

private:
    explicit EchoCancelledMicrophone(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// --echo-test: plays a few seconds of tones through the speaker while
/// recording with the plain microphone, then again with echo cancellation,
/// and reports how much of the speaker each one heard.
int RunEchoTest(int captureDevice);

}  // namespace hc
