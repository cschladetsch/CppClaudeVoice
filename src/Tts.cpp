#include "Tts.hpp"

#include "Audio.hpp"
#include "Process.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cctype>
#include <condition_variable>
#include <deque>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <random>
#include <thread>

namespace hc {
namespace fs = std::filesystem;

Speech::Speech() {
    std::random_device rd;
    workDir_ = fs::temp_directory_path() / std::format("hey-computer-{:08x}", rd());
    fs::create_directories(workDir_);
}

Speech::~Speech() {
    std::error_code ec;
    fs::remove_all(workDir_, ec);
}

std::string SpeakableText(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        switch (c) {
            case '*': case '#': case '`': case '_': case '|': case '>': case '~':
                break;
            case '\n':
                // Paragraph breaks become sentence breaks.
                if (!out.empty() && !std::ispunct(static_cast<unsigned char>(out.back()))) out += ". ";
                else out.push_back(' ');
                break;
            default:
                out.push_back(c);
        }
    }
    return out;
}

std::vector<std::string> SplitSentences(std::string_view text) {
    std::vector<std::string> sentences;
    std::string current;
    for (std::size_t i = 0; i < text.size(); ++i) {
        current.push_back(text[i]);
        const bool terminal = text[i] == '.' || text[i] == '!' || text[i] == '?' || text[i] == ';';
        const bool boundary = i + 1 == text.size() || std::isspace(static_cast<unsigned char>(text[i + 1]));
        if (terminal && boundary && current.size() >= 24) {
            sentences.push_back(std::move(current));
            current.clear();
        }
    }
    if (current.find_first_not_of(" \t") != std::string::npos) {
        // A short tail ("Ok.") sounds better attached to the previous sentence.
        if (!sentences.empty() && current.size() < 24) sentences.back() += current;
        else sentences.push_back(std::move(current));
    }
    for (auto& s : sentences) {
        const auto b = s.find_first_not_of(" \t");
        s.erase(0, b);
    }
    return sentences;
}

std::expected<void, std::string> Speech::Prepare(std::string_view phrase) {
    std::scoped_lock lock{preparedMutex_};
    if (prepared_.contains(phrase)) return {};
    const auto wav = workDir_ / std::format("prepared{}.wav", prepared_.size());
    if (auto ok = Render(SpeakableText(phrase), wav); !ok) return ok;
    std::error_code ec;
    if (!std::filesystem::exists(wav, ec)) return {};  // silent engine: nothing to play
    prepared_.emplace(std::string{phrase}, wav);
    return {};
}

std::expected<void, std::string> Speech::SayPrepared(std::string_view phrase) {
    std::filesystem::path wav;
    {
        std::scoped_lock lock{preparedMutex_};
        if (auto it = prepared_.find(phrase); it != prepared_.end()) wav = it->second;
    }
    if (wav.empty()) return Say(phrase);
    interrupted_ = false;
    return speaker::PlayFile(wav, &interrupted_);
}

std::expected<void, std::string> Speech::Say(std::string_view text) {
    interrupted_ = false;
    const auto sentences = SplitSentences(SpeakableText(text));
    if (sentences.empty()) return {};

    struct Rendered {
        fs::path wav;
        std::optional<std::string> error;
    };
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Rendered> ready;
    bool producerDone = false;

    std::jthread producer([&](std::stop_token stop) {
        for (std::size_t i = 0; i < sentences.size() && !stop.stop_requested(); ++i) {
            Rendered r{.wav = WorkDir() / std::format("s{}.wav", i), .error = std::nullopt};
            if (auto ok = Render(sentences[i], r.wav); !ok) r.error = ok.error();
            {
                std::scoped_lock lock{mutex};
                ready.push_back(std::move(r));
            }
            cv.notify_one();
        }
        std::scoped_lock lock{mutex};
        producerDone = true;
        cv.notify_one();
    });

    std::optional<std::string> firstError;
    for (;;) {
        Rendered next;
        {
            std::unique_lock lock{mutex};
            cv.wait(lock, [&] { return !ready.empty() || producerDone; });
            if (ready.empty()) break;
            next = std::move(ready.front());
            ready.pop_front();
        }
        std::error_code ec;
        if (interrupted_) {  // barged in: stop rendering and drop what's left
            fs::remove(next.wav, ec);
            break;
        }
        if (next.error) {
            if (!firstError) firstError = next.error;
            continue;
        }
        if (fs::exists(next.wav, ec)) {
            if (auto ok = speaker::PlayFile(next.wav, &interrupted_); !ok && !firstError) firstError = ok.error();
            fs::remove(next.wav, ec);
        }
    }
    if (firstError) return std::unexpected(*firstError);
    return {};
}

namespace {

std::expected<void, std::string> WriteText(const fs::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text << '\n';
    if (!out) return std::unexpected(std::format("cannot write {}", file.string()));
    return {};
}

class PiperSpeech final : public Speech {
public:
    PiperSpeech(fs::path exe, ModelManager::PiperVoice voice, bool verbose)
        : exe_(std::move(exe)), voice_(std::move(voice)), verbose_(verbose) {}

protected:
    std::expected<void, std::string> Render(const std::string& sentence, const fs::path& wav) override {
        fs::path txt = wav;
        txt.replace_extension(".txt");
        if (auto ok = WriteText(txt, sentence); !ok) return ok;
        const std::array<std::string, 7> argv{exe_.string(), "--model", voice_.model.string(), "--config",
                                              voice_.config.string(), "--output_file", wav.string()};
        auto rc = RunProcess(argv, {.stdinFile = txt, .quiet = !verbose_});
        std::error_code ec;
        fs::remove(txt, ec);
        if (!rc) return std::unexpected(rc.error());
        if (*rc != 0) return std::unexpected(std::format("piper exited with {}", *rc));
        return {};
    }

private:
    fs::path exe_;
    ModelManager::PiperVoice voice_;
    bool verbose_;
};

class EspeakSpeech final : public Speech {
public:
    EspeakSpeech(std::string voice, bool verbose) : voice_(std::move(voice)), verbose_(verbose) {}

protected:
    std::expected<void, std::string> Render(const std::string& sentence, const fs::path& wav) override {
        fs::path txt = wav;
        txt.replace_extension(".txt");
        if (auto ok = WriteText(txt, sentence); !ok) return ok;
        const std::array<std::string, 7> argv{"espeak-ng", "-v", voice_, "-w", wav.string(), "-f", txt.string()};
        auto rc = RunProcess(argv, {.stdinFile = std::nullopt, .quiet = !verbose_});
        std::error_code ec;
        fs::remove(txt, ec);
        if (!rc) return std::unexpected(std::format("{} (is espeak-ng installed and on PATH?)", rc.error()));
        if (*rc != 0) return std::unexpected(std::format("espeak-ng exited with {}", *rc));
        return {};
    }

private:
    std::string voice_;
    bool verbose_;
};

}  // namespace

std::expected<std::unique_ptr<Speech>, std::string> MakeSpeech(const Config& config, ModelManager& models) {
    switch (config.tts) {
        case TtsEngine::None:
            return std::make_unique<SilentSpeech>();
        case TtsEngine::Espeak:
            return std::make_unique<EspeakSpeech>(config.espeakVoice, config.verbose);
        case TtsEngine::Piper: {
            auto voice = models.EnsurePiperVoice(config.piperVoice);
            if (!voice) return std::unexpected(voice.error());
            fs::path exe;
            if (config.piperExe) {
                exe = *config.piperExe;
            } else {
                auto fetched = models.EnsurePiperExecutable();
                if (!fetched) return std::unexpected(fetched.error());
                exe = *fetched;
            }
            spdlog::info("tts: piper {} with voice {}", exe.string(), config.piperVoice);
            return std::make_unique<PiperSpeech>(std::move(exe), std::move(*voice), config.verbose);
        }
    }
    return std::unexpected("unknown TTS engine");
}


}  // namespace hc
