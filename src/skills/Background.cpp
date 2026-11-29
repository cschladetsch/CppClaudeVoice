#include "skills/Background.hpp"

#include "Ollama.hpp"

namespace hc {

AskFn OllamaAsk(const Config& config, std::string model) {
    OllamaOptions options;
    options.baseUrl = config.ollamaUrl;
    options.model = std::move(model);
    options.numCtx = config.ollamaContext;
    return [options](std::string_view prompt, const std::vector<std::string>& images) {
        return OllamaAskOnce(options, prompt, images);
    };
}

BackgroundAnswer::~BackgroundAnswer() { Wait(); }

bool BackgroundAnswer::Start(std::function<std::string()> work) {
    std::scoped_lock lock{mutex_};
    if (busy_) return false;
    busy_ = true;
    if (worker_.joinable()) worker_.join();  // finished: its answer is already queued
    worker_ = std::jthread{[this, work = std::move(work)] {
        std::string answer = work();
        std::scoped_lock done{mutex_};
        if (!answer.empty()) answers_.push_back(std::move(answer));
        busy_ = false;
    }};
    return true;
}

bool BackgroundAnswer::Busy() const {
    std::scoped_lock lock{mutex_};
    return busy_;
}

std::vector<std::string> BackgroundAnswer::Take() {
    std::scoped_lock lock{mutex_};
    return std::exchange(answers_, {});
}

void BackgroundAnswer::Wait() {
    std::jthread done;
    {
        std::scoped_lock lock{mutex_};
        done = std::move(worker_);
    }
    if (done.joinable()) done.join();
}

}  // namespace hc
