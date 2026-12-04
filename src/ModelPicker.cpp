#include "ModelPicker.hpp"

#include "ChatBackend.hpp"
#include "Config.hpp"
#include "Http.hpp"
#include "Models.hpp"
#include "Ollama.hpp"
#include "Refiner.hpp"
#include "Training.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <utility>

namespace hc {
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

/// Lower case letters and digits only: "Dolphin 3" and "dolphin3:8b" compare alike.
std::string Squash(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// The words of s, lower case: "huihui_ai/qwen3-abliterated:8b" -> huihui ai qwen3 abliterated 8b.
std::vector<std::string> Words(std::string_view s) {
    std::vector<std::string> words;
    std::string w;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            w += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (!w.empty()) {
            words.push_back(std::move(w));
            w.clear();
        }
    }
    if (!w.empty()) words.push_back(std::move(w));
    return words;
}

/// The model's own name without its owner or tag: "huihui_ai/qwen3-abliterated:8b" -> qwen3abliterated.
std::string BareName(std::string_view s) {
    if (auto slash = s.rfind('/'); slash != std::string_view::npos) s.remove_prefix(slash + 1);
    if (auto colon = s.find(':'); colon != std::string_view::npos) s = s.substr(0, colon);
    if (auto dot = s.rfind('.'); dot != std::string_view::npos && s.size() - dot <= 12) s = s.substr(0, dot);
    return Squash(s);
}

/// "dolphin three", "llama three point one": number words as digits, as model names spell them.
std::string Digits(std::string_view spoken) {
    static constexpr std::array<std::string_view, 21> kNumbers{
        "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten",
        "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen", "twenty"};
    std::string out;
    for (const auto& w : Words(spoken)) {
        std::string word = w;
        if (auto it = std::ranges::find(kNumbers, w); it != kNumbers.end()) {
            word = std::to_string(it - kNumbers.begin());
        } else if (w == "point" || w == "dot") {
            word = ".";
        }
        if (!out.empty()) out += ' ';
        out += word;
    }
    return out;
}

bool ContainsAny(std::string_view haystack, std::span<const std::string_view> needles) {
    const std::string h = Squash(haystack);
    return std::ranges::any_of(needles, [&](std::string_view n) { return h.find(n) != std::string::npos; });
}

}  // namespace

std::optional<std::string> MatchModelName(std::string_view spokenText, std::span<const std::string> names) {
    for (const auto& n : names) {
        if (n == spokenText) return n;  // picked from a list
    }
    const std::string digits = Digits(spokenText);
    const std::string_view spoken = digits;
    const std::string want = Squash(spoken);
    if (want.empty() || names.empty()) return std::nullopt;
    for (const auto& n : names) {
        if (Squash(n) == want) return n;
    }
    for (const auto& n : names) {
        if (BareName(n) == want) return n;
    }
    // "dolphin" -> "dolphin3:8b"; the shortest such name is the likeliest.
    std::optional<std::string> best;
    for (const auto& n : names) {
        if (BareName(n).starts_with(want) && (!best || n.size() < best->size())) best = n;
    }
    if (best) return best;
    // Shared words, each spoken word found somewhere in the name.
    const auto spokenWords = Words(spoken);
    int bestScore = 0;
    for (const auto& n : names) {
        const std::string squashed = Squash(n);
        int score = 0;
        for (const auto& w : spokenWords) {
            if (w.size() >= 3 && squashed.find(w) != std::string::npos) score += static_cast<int>(w.size());
        }
        if (score > bestScore || (score == bestScore && score > 0 && best && n.size() < best->size())) {
            bestScore = score;
            best = n;
        }
    }
    return best;
}

std::vector<std::string> ImageModelFiles(const fs::path& dir) {
    std::vector<std::string> files;
    std::error_code ec;
    for (fs::directory_iterator it{dir, ec}, end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string ext = it->path().extension().string();
        for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".gguf" || ext == ".safetensors" || ext == ".ckpt") files.push_back(it->path().filename().string());
    }
    std::ranges::sort(files);
    return files;
}

std::optional<std::string> PersonaPrompt(std::string_view persona) {
    if (persona == "default") return std::string{kDefaultSystemPrompt};
    if (persona == "adult") return std::string{kAdultSystemPrompt};
    return std::nullopt;
}

int StepsForModel(std::string_view model, int configured) {
    static constexpr std::array<std::string_view, 5> kFew{"turbo", "lightning", "hyper", "lcm", "schnell"};
    if (configured > 4 || ContainsAny(model, kFew)) return configured;
    return 20;
}

int SizeForModel(std::string_view model, int configured) {
    static constexpr std::array<std::string_view, 3> kXl{"sdxl", "xl", "pony"};
    // sd_turbo is SD 2.1 at 512; sdxl_turbo is XL.
    if (configured == 512 && ContainsAny(BareName(model), kXl)) return 1024;
    return configured;
}

ModelPicker::ModelPicker(ChatBackend& chat, Options options)
    : chat_(chat), options_(std::move(options)), image_(options_.image), persona_(options_.persona) {}

std::string ModelPicker::Chat() const { return chat_.Model(); }

std::string ModelPicker::Image() const {
    std::scoped_lock lock{mutex_};
    return image_;
}

std::string ModelPicker::Persona() const {
    std::scoped_lock lock{mutex_};
    return persona_;
}

std::expected<std::vector<std::string>, std::string> ModelPicker::ChatModels() const {
    std::vector<std::string> names;
    if (options_.listChat) {
        auto listed = options_.listChat();
        if (!listed) return std::unexpected(listed.error());
        names = std::move(*listed);
    }
    if (const auto now = Chat(); !now.empty() && std::ranges::find(names, now) == names.end()) names.push_back(now);
    std::ranges::sort(names);
    return names;
}

std::expected<std::vector<std::string>, std::string> ModelPicker::ImageModels() const {
    std::vector<std::string> names;
    if (options_.listImage) {
        auto listed = options_.listImage();
        if (!listed) return std::unexpected(listed.error());
        names = std::move(*listed);
    }
    std::ranges::sort(names);
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

std::expected<std::string, std::string> ModelPicker::UseChat(std::string_view name) {
    std::string chosen{name};
    if (options_.chatBackend == "ollama") {
        auto names = ChatModels();
        if (!names) return std::unexpected(names.error());
        auto match = MatchModelName(name, *names);
        if (!match) return std::unexpected(std::format("there's no model called {} (pull it first: ollama pull NAME)", name));
        chosen = *match;
    }
    // Anthropic's models can't be listed here: the name is taken as given.
    if (chosen.empty()) return std::unexpected("which model?");
    chat_.SetModel(chosen);
    spdlog::info("llm: now using {}", chosen);
    Save(json{{options_.chatKey, chosen}});
    return chosen;
}

std::expected<std::string, std::string> ModelPicker::UseImage(std::string_view name) {
    auto names = ImageModels();
    if (!names) return std::unexpected(names.error());
    std::optional<std::string> match = MatchModelName(name, *names);
    if (!match) return std::unexpected(std::format("there's no picture model called {}", name));
    {
        std::scoped_lock lock{mutex_};
        image_ = *match;
    }
    spdlog::info("pictures: now using {}", *match);
    Save(json{{"image-model", *match}});
    return *match;
}

std::expected<std::string, std::string> ModelPicker::UsePersona(std::string_view name) {
    if (options_.personaLocked) {
        return std::unexpected("the system prompt comes from --system or --system-file, so the persona can't change");
    }
    std::string p = Squash(name);
    auto prompt = PersonaPrompt(p);
    if (!prompt) return std::unexpected(std::format("there's no persona called {} (default or adult)", name));
    chat_.SetSystemPrompt(*prompt);
    {
        std::scoped_lock lock{mutex_};
        persona_ = p;
    }
    spdlog::info("persona: now {}", p);
    Save(json{{"persona", p}});
    return p;
}

std::expected<std::vector<std::string>, std::string> ModelPicker::InputModels() const {
    std::vector<std::string> names;
    if (options_.listInput) {
        auto listed = options_.listInput();
        if (!listed) return std::unexpected(listed.error());
        names = std::move(*listed);
    }
    if (options_.input != nullptr) {
        if (auto now = options_.input->Model(); !now.empty() && std::ranges::find(names, now) == names.end()) {
            names.push_back(now);
        }
    }
    std::ranges::sort(names);
    return names;
}

std::string ModelPicker::Input() const {
    if (options_.input == nullptr || !options_.input->Enabled()) return "off";
    return options_.input->Model();
}

std::expected<std::string, std::string> ModelPicker::UseInput(std::string_view name) {
    if (options_.input == nullptr) return std::unexpected("there's no input model in this mode");
    const std::string want = Squash(name);
    if (want == "off" || want == "none" || want == "nothing" || want == "no") {
        options_.input->SetEnabled(false);
        spdlog::info("input model: off (requests go to the chat model as heard)");
        Save(json{{"refine", false}});
        return std::string{"off"};
    }
    if (want == "on") {
        options_.input->SetEnabled(true);
        Save(json{{"refine", true}});
        return options_.input->Model();
    }
    std::string chosen{name};
    if (options_.listInput) {
        auto names = InputModels();
        if (!names) return std::unexpected(names.error());
        auto match = MatchModelName(name, *names);
        if (!match) return std::unexpected(std::format("there's no model called {} (pull it first: ollama pull NAME)", name));
        chosen = *match;
    }
    options_.input->SetModel(chosen);
    options_.input->SetEnabled(true);
    spdlog::info("input model: now {}", chosen);
    Save(json{{"refine-model", chosen}, {"refine", true}});
    return chosen;
}

void ModelPicker::Save(const json& changes) const {
    if (options_.settingsFile.empty()) return;
    if (auto ok = ApplySettings(options_.settingsFile, changes); !ok) spdlog::warn("saving the model choice: {}", ok.error());
}

json ModelPicker::ToJson() const {
    json chat{{"backend", options_.chatBackend}, {"current", Chat()}, {"options", json::array()}};
    if (auto names = ChatModels()) {
        chat["options"] = *names;
    } else {
        chat["options"] = json::array({Chat()});
        chat["error"] = names.error();
    }
    const std::string image = Image();
    json imageJson{{"current", image}, {"options", json::array()}};
    if (auto names = ImageModels()) {
        imageJson["options"] = *names;
    } else {
        imageJson["error"] = names.error();
    }
    // The default sd.cpp model is a URL: show it by file name, as the store keeps it.
    std::string shown = image;
    if (image.starts_with("https://")) {
        shown = image.substr(image.rfind('/') + 1);
        if (auto q = shown.find('?'); q != std::string::npos) shown.erase(q);
    }
    imageJson["shown"] = shown;
    json persona{{"current", Persona()}, {"options", json::array({"default", "adult"})}, {"locked", options_.personaLocked}};
    json all{{"chat", chat}, {"image", imageJson}, {"persona", persona}};
    if (options_.input != nullptr) {
        json input{{"current", options_.input->Model()}, {"enabled", options_.input->Enabled()}, {"options", json::array()}};
        if (auto names = InputModels()) {
            input["options"] = *names;
        } else {
            input["options"] = json::array({options_.input->Model()});
            input["error"] = names.error();
        }
        all["input"] = std::move(input);
    }
    return all;
}

std::shared_ptr<ModelPicker> MakeModelPicker(ChatBackend& chat, const Config& config, fs::path settingsFile,
                                             Refiner* input) {
    const bool anthropic = config.llm == LlmBackend::Anthropic;
    ModelPicker::Options o;
    o.chatBackend = anthropic ? "anthropic" : "ollama";
    o.chatKey = anthropic ? "model" : "ollama-model";
    if (!anthropic) {
        o.listChat = [url = config.ollamaUrl] {
            OllamaOptions ollama;
            ollama.baseUrl = url;
            ollama.timeout = std::chrono::seconds{5};
            return OllamaClient{ollama}.ListModels();
        };
    }
    o.image = config.imageModel;
    o.listImage = [config]() -> std::expected<std::vector<std::string>, std::string> {
        std::vector<std::string> names;
        if (config.imageBackend != "a1111") names = ImageModelFiles(ModelManager{config.modelHome}.Home() / "sd-models");
        if (config.imageBackend != "sdcpp") {
            // AUTOMATIC1111 / Forge, if it's running: its checkpoints by title.
            if (auto text = HttpGetText(config.imageUrl + "/sdapi/v1/sd-models", std::chrono::seconds{2}, std::size_t{4} << 20)) {
                const auto j = json::parse(*text, nullptr, false);
                if (j.is_array()) {
                    for (const auto& m : j) {
                        if (m.is_object() && m.contains("title") && m["title"].is_string()) names.push_back(m["title"].get<std::string>());
                    }
                }
            }
        }
        return names;
    };
    o.persona = config.persona;
    o.personaLocked = config.customPrompt.has_value();
    o.settingsFile = std::move(settingsFile);
    o.input = input;
    o.listInput = [url = config.ollamaUrl] {
        OllamaOptions ollama;
        ollama.baseUrl = url;
        ollama.timeout = std::chrono::seconds{5};
        return OllamaClient{ollama}.ListModels();
    };
    return std::make_shared<ModelPicker>(chat, std::move(o));
}

}  // namespace hc
