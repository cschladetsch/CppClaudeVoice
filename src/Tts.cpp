#include "Tts.hpp"

#include "Audio.hpp"
#include "Process.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cctype>
#include <condition_variable>
#include <deque>
#include <format>
#include <map>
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

std::vector<VoicePart> SplitVoices(std::string_view text) {
    std::vector<VoicePart> parts;
    auto plain = [&](std::string_view t) {
        if (t.empty()) return;
        if (!parts.empty() && parts.back().lang.empty()) parts.back().text += t;
        else parts.push_back({.lang = {}, .text = std::string{t}, .fallback = {}});
    };
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto open = text.find("[[", pos);
        const auto colon = open == std::string_view::npos ? open : text.find(':', open);
        const auto close = open == std::string_view::npos ? open : text.find("]]", open);
        if (open == std::string_view::npos || close == std::string_view::npos || colon == std::string_view::npos ||
            colon > close || colon - open - 2 > 8) {
            plain(text.substr(pos));
            break;
        }
        plain(text.substr(pos, open - pos));
        const std::string_view body = text.substr(colon + 1, close - colon - 1);
        const auto bar = body.find('|');
        parts.push_back({.lang = std::string{text.substr(open + 2, colon - open - 2)},
                         .text = std::string{body.substr(0, bar)},
                         .fallback = bar == std::string_view::npos ? std::string{} : std::string{body.substr(bar + 1)}});
        pos = close + 2;
    }
    return parts;
}

std::string DisplayText(std::string_view text) {
    std::string out;
    for (const auto& p : SplitVoices(text)) {
        out += p.text;
        if (!p.lang.empty() && !p.fallback.empty() && p.fallback != p.text) out += " (" + p.fallback + ")";
    }
    return out;
}

std::string VoiceMark(std::string_view lang, std::string_view text, std::string_view fallback) {
    auto clean = [](std::string_view t) {
        std::string s{t};
        for (char& c : s) {
            if (c == '[' || c == ']' || c == '|') c = ' ';
        }
        return s;
    };
    return std::format("[[{}:{}|{}]]", lang, clean(text), clean(fallback));
}

std::string ForeignVoice(const Config& config, std::string_view lang) {
    if (auto v = Setting(config, std::format("voices.{}", lang)); !v.empty()) return v == "none" ? std::string{} : v;
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 20> kVoices{{
        {"fr", "fr_FR-siwis-medium"},       {"de", "de_DE-kerstin-medium"},   {"es", "es_ES-sharvard-medium"},
        {"it", "it_IT-paola-medium"},       {"pt", "pt_BR-faber-medium"},     {"nl", "nl_NL-mls-medium"},
        {"ru", "ru_RU-irina-medium"},       {"zh", "zh_CN-huayan-medium"},    {"pl", "pl_PL-gosia-medium"},
        {"sv", "sv_SE-nst-medium"},         {"tr", "tr_TR-dfki-medium"},      {"uk", "uk_UA-ukrainian_tts-medium"},
        {"el", "el_GR-rapunzelina-low"},    {"vi", "vi_VN-vais1000-medium"},  {"ar", "ar_JO-kareem-medium"},
        {"da", "da_DK-talesyntese-medium"}, {"fi", "fi_FI-harri-medium"},     {"no", "no_NO-talesyntese-medium"},
        {"cs", "cs_CZ-jirka-medium"},       {"ca", "ca_ES-upc_ona-medium"},
    }};
    for (const auto& [code, voice] : kVoices) {
        if (code == lang) return std::string{voice};
    }
    return {};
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

bool SpeechFeed::Add(std::string_view delta) {
    {
        std::scoped_lock lock{mutex_};
        if (cancelled_) return false;
        buffer_.append(delta);
        // Hold the first piece only until it is a sentence; later ones gather
        // a little more so the voice doesn't stop and start on every clause.
        const auto at = SplitPoint(buffer_, first_ ? 12 : 60);
        if (at == std::string::npos) return true;
        pieces_.push_back(buffer_.substr(0, at));
        buffer_.erase(0, at);
        first_ = false;
    }
    cv_.notify_one();
    return true;
}

void SpeechFeed::AddWhole(std::string_view text) {
    {
        std::scoped_lock lock{mutex_};
        if (cancelled_) return;
        pieces_.emplace_back(text);
    }
    cv_.notify_one();
}

void SpeechFeed::Finish() {
    {
        std::scoped_lock lock{mutex_};
        if (buffer_.find_first_not_of(" \t\r\n") != std::string::npos) pieces_.push_back(std::move(buffer_));
        buffer_.clear();
        finished_ = true;
    }
    cv_.notify_all();
}

std::optional<std::string> SpeechFeed::Next() {
    std::unique_lock lock{mutex_};
    cv_.wait(lock, [&] { return !pieces_.empty() || finished_ || cancelled_; });
    if (cancelled_ || pieces_.empty()) return std::nullopt;
    std::string piece = std::move(pieces_.front());
    pieces_.pop_front();
    return piece;
}

void SpeechFeed::Cancel() {
    {
        std::scoped_lock lock{mutex_};
        cancelled_ = true;
    }
    cv_.notify_all();
}

bool SpeechFeed::Cancelled() const {
    std::scoped_lock lock{mutex_};
    return cancelled_;
}

std::size_t SpeechFeed::SplitPoint(std::string_view buf, std::size_t minChars) {
    std::size_t best = std::string_view::npos;
    int depth = 0;  // inside [[lang:...]]
    for (std::size_t i = 0; i < buf.size(); ++i) {
        if (buf.substr(i, 2) == "[[") {
            ++depth;
            ++i;
            continue;
        }
        if (depth > 0) {
            if (buf.substr(i, 2) == "]]") {
                --depth;
                ++i;
            }
            continue;
        }
        const char c = buf[i];
        std::size_t end = std::string_view::npos;
        if (c == '\n') {
            end = i + 1;
        } else if ((c == '.' || c == '!' || c == '?') && i + 1 < buf.size() &&
                   std::isspace(static_cast<unsigned char>(buf[i + 1]))) {
            end = i + 1;
        }
        if (end != std::string_view::npos && end >= minChars) best = end;
    }
    return best;
}

void Speech::Interrupt() {
    interrupted_ = true;
    std::scoped_lock lock{feedMutex_};
    if (feed_) feed_->Cancel();  // also ends a wait for the LLM's first words
}

std::expected<void, std::string> Speech::Say(std::string_view text) {
    return SayStreamed([text](SpeechFeed& feed) { feed.AddWhole(text); });
}

std::expected<void, std::string> Speech::SayStreamed(const std::function<void(SpeechFeed&)>& produce,
                                                     const std::function<void()>& onFirstSound) {
    bool sounded = false;
    interrupted_ = false;
    struct Line {
        std::string lang;  // "" = usual voice
        std::string text;
        std::string fallback;
    };
    auto toLines = [this](std::string_view text) {
        std::vector<Line> lines;
        for (const auto& part : SplitVoices(text)) {
            if (!part.lang.empty() && CanSpeak(part.lang)) {
                lines.push_back({part.lang, part.text, part.fallback});
                continue;
            }
            const std::string said =
                part.lang.empty() ? part.text : (part.fallback.empty() ? part.text : part.fallback);
            // A short plain piece ("is") joins the line before it rather than standing alone.
            for (auto& s : SplitSentences(SpeakableText(said))) lines.push_back({{}, std::move(s), {}});
        }
        return lines;
    };

    struct Rendered {
        fs::path wav;
        std::optional<std::string> error;
    };
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Rendered> ready;
    bool rendererDone = false;
    SpeechFeed feed;
    {
        std::scoped_lock lock{feedMutex_};
        feed_ = &feed;
    }
    struct Detach {
        Speech& self;
        ~Detach() {
            std::scoped_lock lock{self.feedMutex_};
            self.feed_ = nullptr;
        }
    } detach{*this};

    // Three stages: produce writes text, the renderer turns finished
    // sentences into WAVs, and this thread plays them in order.
    std::jthread writer([&] {
        try {
            produce(feed);
        } catch (const std::exception& e) {
            spdlog::error("speech: {}", e.what());
        }
        feed.Finish();
    });
    std::jthread renderer([&](std::stop_token stop) {
        std::size_t n = 0;
        while (auto piece = feed.Next()) {
            for (const Line& line : toLines(*piece)) {
                if (stop.stop_requested()) break;
                Rendered r{.wav = WorkDir() / std::format("s{}.wav", n++), .error = std::nullopt};
                if (line.lang.empty()) {
                    if (auto ok = Render(line.text, r.wav); !ok) r.error = ok.error();
                } else if (auto ok = RenderIn(line.lang, line.text, r.wav); !ok) {
                    spdlog::warn("tts: no {} voice ({}); saying it in the usual voice", line.lang, ok.error());
                    const std::string backup = SpeakableText(line.fallback.empty() ? line.text : line.fallback);
                    if (auto again = Render(backup, r.wav); !again) r.error = again.error();
                }
                {
                    std::scoped_lock lock{mutex};
                    ready.push_back(std::move(r));
                }
                cv.notify_one();
            }
            if (stop.stop_requested()) break;
        }
        std::scoped_lock lock{mutex};
        rendererDone = true;
        cv.notify_one();
    });

    std::optional<std::string> firstError;
    for (;;) {
        Rendered next;
        {
            std::unique_lock lock{mutex};
            cv.wait(lock, [&] { return !ready.empty() || rendererDone; });
            if (ready.empty()) break;
            next = std::move(ready.front());
            ready.pop_front();
        }
        std::error_code ec;
        if (interrupted_) {  // barged in: stop the writer and renderer, drop what's left
            fs::remove(next.wav, ec);
            break;
        }
        if (next.error) {
            if (!firstError) firstError = next.error;
            continue;
        }
        if (!sounded && onFirstSound) onFirstSound();
        sounded = true;
        if (fs::exists(next.wav, ec)) {
            if (auto ok = speaker::PlayFile(next.wav, &interrupted_); !ok && !firstError) firstError = ok.error();
            fs::remove(next.wav, ec);
        }
    }
    feed.Cancel();
    renderer.request_stop();
    renderer.join();
    writer.join();
    {
        std::error_code ec;
        for (const auto& r : ready) fs::remove(r.wav, ec);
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
    PiperSpeech(fs::path exe, ModelManager::PiperVoice voice, double speed, double pitch, bool verbose,
                ModelManager* models, const Config* config)
        : exe_(std::move(exe)), voice_(std::move(voice)), speed_(speed), pitch_(pitch), verbose_(verbose),
          models_(models), config_(config) {}

protected:
    std::expected<void, std::string> Render(const std::string& sentence, const fs::path& wav) override {
        return RenderWith(voice_, pitch_, sentence, wav);
    }

    bool CanSpeak(std::string_view lang) const override {
        return models_ && config_ && !ForeignVoice(*config_, lang).empty();
    }

    std::expected<void, std::string> RenderIn(std::string_view lang, const std::string& sentence,
                                              const fs::path& wav) override {
        const std::string name = config_ ? ForeignVoice(*config_, lang) : std::string{};
        if (name.empty() || !models_) return std::unexpected(std::format("no voice for {}", lang));
        std::unique_lock lock{foreignMutex_};
        auto it = foreign_.find(name);
        if (it == foreign_.end()) {
            spdlog::info("tts: fetching the {} voice {} (first time only)", lang, name);
            auto voice = models_->EnsurePiperVoice(name);
            if (!voice) return std::unexpected(voice.error());
            it = foreign_.emplace(name, std::move(*voice)).first;
        }
        const ModelManager::PiperVoice voice = it->second;
        lock.unlock();
        return RenderWith(voice, 1.0, sentence, wav);  // its own natural pitch
    }

private:
    std::expected<void, std::string> RenderWith(const ModelManager::PiperVoice& voice, double pitch,
                                                const std::string& sentence, const fs::path& wav) {
        fs::path txt = wav;
        txt.replace_extension(".txt");
        if (auto ok = WriteText(txt, sentence); !ok) return ok;
        // length_scale > 1 is slower. The pitch shift slows it too, so leave that part out.
        const double lengthScale = pitch / speed_;
        const std::array<std::string, 9> argv{exe_.string(),          "--model",       voice.model.string(),
                                              "--config",             voice.config.string(), "--output_file",
                                              wav.string(),           "--length_scale", std::format("{:.3f}", lengthScale)};
        auto rc = RunProcess(argv, {.stdinFile = txt, .quiet = !verbose_});
        std::error_code ec;
        fs::remove(txt, ec);
        if (!rc) return std::unexpected(rc.error());
        if (*rc != 0) return std::unexpected(std::format("piper exited with {}", *rc));
        if (pitch != 1.0) return ScaleWavPitch(wav, pitch);
        return {};
    }

    fs::path exe_;
    ModelManager::PiperVoice voice_;
    double speed_;
    double pitch_;
    bool verbose_;
    ModelManager* models_;
    const Config* config_;
    std::mutex foreignMutex_;
    std::map<std::string, ModelManager::PiperVoice, std::less<>> foreign_;
};

class EspeakSpeech final : public Speech {
public:
    EspeakSpeech(std::string voice, bool verbose) : voice_(std::move(voice)), verbose_(verbose) {}

protected:
    std::expected<void, std::string> Render(const std::string& sentence, const fs::path& wav) override {
        return RenderWith(voice_, sentence, wav);
    }
    bool CanSpeak(std::string_view) const override { return true; }  // espeak-ng knows most languages
    std::expected<void, std::string> RenderIn(std::string_view lang, const std::string& sentence,
                                              const fs::path& wav) override {
        return RenderWith(std::string{lang}, sentence, wav);
    }

private:
    std::expected<void, std::string> RenderWith(const std::string& voice, const std::string& sentence,
                                                const fs::path& wav) {
        fs::path txt = wav;
        txt.replace_extension(".txt");
        if (auto ok = WriteText(txt, sentence); !ok) return ok;
        const std::array<std::string, 7> argv{"espeak-ng", "-v", voice, "-w", wav.string(), "-f", txt.string()};
        auto rc = RunProcess(argv, {.stdinFile = std::nullopt, .quiet = !verbose_});
        std::error_code ec;
        fs::remove(txt, ec);
        if (!rc) return std::unexpected(std::format("{} (is espeak-ng installed and on PATH?)", rc.error()));
        if (*rc != 0) return std::unexpected(std::format("espeak-ng exited with {}", *rc));
        return {};
    }

    std::string voice_;
    bool verbose_;
};

}  // namespace

std::expected<void, std::string> ScaleWavPitch(const fs::path& wav, double factor) {
    std::fstream f(wav, std::ios::binary | std::ios::in | std::ios::out);
    if (!f) return std::unexpected(std::format("cannot open {}", wav.string()));
    char riff[12];
    if (!f.read(riff, 12) || std::string_view{riff, 4} != "RIFF" || std::string_view{riff + 8, 4} != "WAVE") {
        return std::unexpected(std::format("{} is not a WAV file", wav.string()));
    }
    auto le32 = [](const unsigned char* p) {
        return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 |
               static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[3]) << 24;
    };
    for (;;) {  // find the "fmt " chunk
        unsigned char head[8];
        if (!f.read(reinterpret_cast<char*>(head), 8)) return std::unexpected(std::format("{}: no fmt chunk", wav.string()));
        const std::uint32_t size = le32(head + 4);
        if (std::string_view{reinterpret_cast<char*>(head), 4} != "fmt ") {
            f.seekg(size + (size & 1u), std::ios::cur);
            continue;
        }
        if (size < 16) return std::unexpected(std::format("{}: bad fmt chunk", wav.string()));
        const auto at = f.tellg();
        unsigned char fmt[16];
        if (!f.read(reinterpret_cast<char*>(fmt), 16)) return std::unexpected(std::format("{}: bad fmt chunk", wav.string()));
        const std::uint32_t rate = le32(fmt + 4);
        const std::uint32_t blockAlign = static_cast<std::uint32_t>(fmt[12]) | static_cast<std::uint32_t>(fmt[13]) << 8;
        const auto newRate = static_cast<std::uint32_t>(std::lround(rate * factor));
        const std::uint32_t byteRate = newRate * blockAlign;
        for (int i = 0; i < 4; ++i) {
            fmt[4 + i] = static_cast<unsigned char>(newRate >> (8 * i));
            fmt[8 + i] = static_cast<unsigned char>(byteRate >> (8 * i));
        }
        f.seekp(at);
        f.write(reinterpret_cast<const char*>(fmt), 16);
        if (!f) return std::unexpected(std::format("cannot write {}", wav.string()));
        return {};
    }
}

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
            spdlog::info("tts: piper {} with voice {} (speed {}, pitch {})", exe.string(), config.piperVoice,
                         config.voiceSpeed, config.voicePitch);
            return std::make_unique<PiperSpeech>(std::move(exe), std::move(*voice), config.voiceSpeed,
                                                 config.voicePitch, config.verbose, &models, &config);
        }
    }
    return std::unexpected("unknown TTS engine");
}


}  // namespace hc
