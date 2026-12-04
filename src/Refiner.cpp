#include "Refiner.hpp"

#include "Http.hpp"
#include "Ollama.hpp"

#include <nlohmann/json.hpp>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <array>
#include <format>
#include <thread>
#include <vector>

namespace hc {
namespace {

constexpr int kFailuresBeforeGivingUp = 3;

std::string Trim(std::string_view s) {
    const auto b = s.find_first_not_of(" \t\r\n\"'`");
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n\"'`");
    return std::string{s.substr(b, e - b + 1)};
}

/// Letters and digits only, lower case: "What's the time?" == "whats the time".
std::string Key(std::string_view s) {
    std::string k;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) k.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return k;
}

}  // namespace

namespace {

/// The command wordings the skills know, as the model is shown them.
constexpr std::string_view kCommands =
    "what time is it | what's the date | what's the weather | what's the weather in CITY tomorrow | set a timer for N minutes | remind me in N minutes to TASK | set an alarm for TIME | remind me at TIME to TASK | cancel the timer | turn it up | turn it down | set the volume to N | mute | unmute | play | pause | stop the music | next song | previous song | what's playing | what's N times N | convert N UNIT to UNIT | note that TEXT | read my notes | remember that TEXT | what do you remember | read my clipboard | summarise my clipboard | take a screenshot | what's on my screen | switch to APP | close APP | minimise everything | find the file NAME | open APP | search for TOPIC | draw SUBJECT | how much battery is left | what's the cpu usage | how much memory am I using | how much disk space is free | what's my ip address | lock the computer | sleep | sleep in N minutes | shut down | restart | new conversation";

const std::string& Prompt() {
    static const std::string prompt = std::string{
R"(You clean up what a speech recogniser heard someone say to their voice assistant, before the assistant acts on it.
- Fix words the recogniser obviously misheard, remove filler (um, uh, like, you know), stutters, repeated words and false starts, and fix punctuation.
- If they are clearly asking the assistant to do one of these things now, rewrite it to the closest wording below, filling in the details they gave:
)"} + std::string{kCommands} + R"(
- A question ABOUT something (how do I shut down Linux? what is a timer?) stays a question. Never turn a question into a command.
- Otherwise keep their meaning and their own words. Keep explicit, crude or adult wording exactly as they said it: never soften, censor or refuse it.
- Never answer, explain or add anything. Reply with only the cleaned-up request on one line.)";
    return prompt;
}

std::vector<std::string> LowerWords(std::string_view s) {
    std::vector<std::string> words;
    std::string w;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '\'') {
            w.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else if (!w.empty()) {
            words.push_back(std::move(w));
            w.clear();
        }
    }
    if (!w.empty()) words.push_back(std::move(w));
    return words;
}

/// Does the rewrite start like one of the commands ("turn it down", "set an alarm for 7 am")?
bool LooksLikeCommand(const std::vector<std::string>& out) {
    std::string_view rest = kCommands;
    while (!rest.empty()) {
        const auto bar = rest.find('|');
        const auto cmd = LowerWords(rest.substr(0, bar));
        rest = bar == std::string_view::npos ? std::string_view{} : rest.substr(bar + 1);
        // The fixed words before the first placeholder (placeholders are upper case in kCommands).
        std::size_t fixed = 0;
        for (const auto& w : cmd) {
            if (w == "n" || w == "city" || w == "time" || w == "task" || w == "unit" || w == "text" || w == "app" ||
                w == "name" || w == "topic" || w == "subject") {
                break;
            }
            ++fixed;
        }
        if (fixed == 0 || out.size() < fixed) continue;
        if (std::equal(cmd.begin(), cmd.begin() + static_cast<std::ptrdiff_t>(fixed), out.begin())) return true;
    }
    return false;
}

/// Share of the rewrite's words that were (roughly) said: a low share means
/// the model answered the question instead of tidying it.
double Overlap(const std::vector<std::string>& out, const std::vector<std::string>& heard) {
    std::size_t counted = 0, found = 0;
    for (const auto& w : out) {
        if (w.size() < 3) continue;
        ++counted;
        for (const auto& h : heard) {
            const std::size_t n = std::min(w.size(), h.size());
            if (h == w || (n >= 4 && w.compare(0, n - 1, h, 0, n - 1) == 0)) {  // "weather"/"whether"-ish slips aside
                ++found;
                break;
            }
        }
    }
    return counted == 0 ? 1.0 : static_cast<double>(found) / static_cast<double>(counted);
}

}  // namespace

std::string_view Refiner::SystemPrompt() { return Prompt(); }

std::optional<std::string> Refiner::Accept(std::string_view heard, std::string_view answer) {
    std::string line{answer};
    if (const auto nl = line.find('\n'); nl != std::string::npos) line.resize(nl);
    line = Trim(line);
    for (std::string_view label : {"Cleaned:", "Cleaned up:", "Output:", "Request:", "Rewritten:"}) {
        if (line.size() > label.size() && std::equal(label.begin(), label.end(), line.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            })) {
            line = Trim(std::string_view{line}.substr(label.size()));
        }
    }
    if (line.empty()) return std::nullopt;
    if (line.size() > heard.size() * 2 + 40) return std::nullopt;  // it answered instead of rewriting
    if (Key(line) == Key(heard)) return std::nullopt;            // nothing changed
    const auto out = LowerWords(line);
    if (!LooksLikeCommand(out) && Overlap(out, LowerWords(heard)) < 0.5) return std::nullopt;  // an answer
    return line;
}

std::optional<std::string> Refiner::Refine(std::string_view heard) {
    std::string model;
    {
        std::scoped_lock lock{mutex_};
        if (!enabled_ || disabled_ || Trim(heard).empty()) return std::nullopt;
        model = model_;
    }
    auto answer = ask_(model, SystemPrompt(), heard);
    std::scoped_lock lock{mutex_};
    if (!answer) {
        if (++failures_ >= kFailuresBeforeGivingUp) {
            disabled_ = true;
            spdlog::warn("tidying up what you say is off until the input model changes: {}", answer.error());
        } else {
            spdlog::debug("refine: {}", answer.error());
        }
        return std::nullopt;
    }
    failures_ = 0;
    auto line = Accept(heard, *answer);
    spdlog::debug("refine ({}): '{}' -> '{}'", model, heard, line.value_or(std::string{heard}));
    return line;
}

bool Refiner::Disabled() const {
    std::scoped_lock lock{mutex_};
    return disabled_;
}

std::string Refiner::Model() const {
    std::scoped_lock lock{mutex_};
    return model_;
}

void Refiner::SetModel(std::string model) {
    std::scoped_lock lock{mutex_};
    model_ = std::move(model);
    failures_ = 0;
    disabled_ = false;
}

bool Refiner::Enabled() const {
    std::scoped_lock lock{mutex_};
    return enabled_;
}

void Refiner::SetEnabled(bool on) {
    std::scoped_lock lock{mutex_};
    enabled_ = on;
    if (on) {
        failures_ = 0;
        disabled_ = false;
    }
}

void WarmUpModels(const Config& config) {
    std::vector<std::string> models;
    if (config.llm == LlmBackend::DeepSeek) models.push_back(config.ollamaModel);
    if (config.refine) {
        const std::string m = config.refineModel.empty() ? config.ollamaModel : config.refineModel;
        if (std::ranges::find(models, m) == models.end()) models.push_back(m);
    }
    for (const auto& model : models) {
        std::thread([url = config.ollamaUrl + "/api/generate", model] {
            // An empty prompt just loads the model.
            const std::string body = nlohmann::json{{"model", model}, {"keep_alive", "30m"}}.dump();
            const std::array<Header, 1> headers{{{"content-type", "application/json"}}};
            auto r = HttpPost(url, headers, body, std::chrono::seconds{180});
            if (r && r->status == 200) spdlog::debug("{} is loaded", model);
            else spdlog::debug("warming up {}: {}", model, r ? std::format("HTTP {}", r->status) : r.error());
        }).detach();
    }
}

std::unique_ptr<Refiner> MakeRefiner(const Config& config) {
    OllamaOptions options;
    options.baseUrl = config.ollamaUrl;
    options.numCtx = 2048;
    options.timeout = std::chrono::seconds{30};  // the first call may load the model
    const std::string model = config.refineModel.empty() ? config.ollamaModel : config.refineModel;
    if (config.refine) spdlog::info("input model: {} tidies what you say first", model);
    return std::make_unique<Refiner>(
        [options](const std::string& m, std::string_view system, std::string_view text) {
            OllamaOptions o = options;
            o.model = m;
            o.systemPrompt = std::string{system};
            return OllamaAskOnce(o, text);
        },
        model, config.refine);
}

}  // namespace hc
