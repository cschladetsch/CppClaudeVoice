#pragma once

#include "Config.hpp"

#include <expected>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace hc {

/// Asks the local model one question, optionally about images (base64).
using AskFn = std::function<std::expected<std::string, std::string>(std::string_view prompt,
                                                                    const std::vector<std::string>& imagesBase64)>;
/// Ollama at config.ollamaUrl with `model` (DeepSeek for text, the vision
/// model for pictures), whichever LLM answers ordinary questions.
AskFn OllamaAsk(const Config& config, std::string model);

/// Slow work (a model call) off the listening loop: Start runs it on a
/// worker thread and its answer comes back through Take, which a skill's
/// Poll returns so it is spoken when ready.
class BackgroundAnswer {
public:
    ~BackgroundAnswer();  // waits for unfinished work
    /// False if work is already running.
    bool Start(std::function<std::string()> work);
    [[nodiscard]] bool Busy() const;
    std::vector<std::string> Take();
    void Wait();

private:
    mutable std::mutex mutex_;
    bool busy_ = false;
    std::vector<std::string> answers_;
    std::jthread worker_;
};

}  // namespace hc
