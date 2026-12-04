#include "skills/ModelSkill.hpp"

#include <cctype>
#include <format>
#include <regex>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "model",
                   .description = "switch models while it runs: \"switch the model to dolphin\", \"switch the image "
                                  "model to juggernaut\", \"use the adult persona\", \"switch the input model to qwen\", "
                                  "\"turn the input model off\", \"what model are you using\", "
                                  "\"list the models\"",
                   .summary = "switch the model I use",
                   .group = "Everyday",
                   .priority = 33,
                   .make = [](const SkillContext& c) -> std::unique_ptr<ISkill> {
                       if (!c.models) return nullptr;
                       return std::make_unique<ModelSkill>(c.models);
                   }});

std::string Clean(std::string_view s) {
    std::string out;
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    while (!out.empty() && (std::ispunct(static_cast<unsigned char>(out.back())) || out.back() == ' ')) out.pop_back();
    const auto b = out.find_first_not_of(" ");
    out = b == std::string::npos ? std::string{} : out.substr(b);
    if (out.starts_with("please ")) out.erase(0, 7);
    if (out.ends_with(" please")) out.erase(out.size() - 7);
    return out;
}

std::optional<std::string> Match(const std::string& text, const std::regex& re) {
    std::smatch m;
    if (!std::regex_match(text, m, re)) return std::nullopt;
    return m[1].str();
}

/// "there's no model called x" -> "There's no model called x."
std::string Sentence(std::string why) {
    if (!why.empty()) why[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(why[0])));
    return why + ".";
}

}  // namespace

std::string SpokenModelName(std::string_view name) {
    if (auto slash = name.rfind('/'); slash != std::string_view::npos) name.remove_prefix(slash + 1);
    for (std::string_view ext : {".gguf", ".safetensors", ".ckpt"}) {
        if (name.ends_with(ext)) name.remove_suffix(ext.size());
    }
    if (auto bracket = name.find(" ["); bracket != std::string_view::npos) name = name.substr(0, bracket);  // A1111 hash
    std::string out;
    for (char c : name) out.push_back(c == ':' || c == '-' || c == '_' ? ' ' : c);
    if (out.ends_with(" latest")) out.erase(out.size() - 7);
    return out;
}

std::optional<std::string> ModelSkill::Handle(std::string_view request) {
    const std::string text = Clean(request);
    using std::regex;
    static const regex kImage{R"((?:switch|change|set)\s+(?:the\s+)?(?:image|picture|drawing)\s+model\s+to\s+(.+))"};
    static const regex kImageUse{R"(use\s+(?:the\s+)?(.+?)\s+(?:model\s+)?for\s+(?:pictures|images|drawings?))"};
    static const regex kInput{R"((?:switch|change|set)\s+(?:the\s+|your\s+)?(?:input|second|clean\s?up|tidy\s?up)\s+model\s+to\s+(?:the\s+)?(.+))"};
    static const regex kInputUse{R"(use\s+(?:the\s+)?(.+?)\s+(?:model\s+)?(?:for|as\s+the)\s+(?:the\s+)?(?:input|input\s+model|second\s+model|clean\s?up|tidying))"};
    static const regex kInputOnOff{R"(turn\s+(?:the\s+)?(?:input\s+model|second\s+model|input\s+clean\s?up|clean\s?up|tidying)\s+(on|off)|turn\s+(on|off)\s+(?:the\s+)?(?:input\s+model|second\s+model|input\s+clean\s?up|clean\s?up|tidying))"};
    static const regex kPersona{R"((?:switch|change|set)\s+(?:the\s+|your\s+)?persona\s+to\s+(?:the\s+)?(\w+))"};
    static const regex kPersonaUse{R"(use\s+(?:the\s+)?(\w+)\s+persona)"};
    static const regex kChat{R"((?:switch|change|set)\s+(?:the\s+|your\s+)?(?:chat\s+|text\s+|language\s+|ai\s+)?model\s+to\s+(?:the\s+)?(.+))"};
    static const regex kChatUse{R"(use\s+(?:the\s+)?model\s+(.+))"};
    static const regex kChatUse2{R"((?:switch\s+to|use)\s+(?:the\s+)?(.+?)\s+model)"};
    static const regex kWhich{R"((?:what|which)\s+(?:ai\s+|chat\s+|language\s+)?model\s+(?:are\s+you\s+using|are\s+you|is\s+this|is\s+running|do\s+you\s+use|are\s+you\s+running))"};
    static const regex kList{R"((?:what|which)\s+models\s+(?:do\s+you\s+have|are\s+(?:installed|there|available)|can\s+i\s+(?:use|pick))|list\s+(?:the\s+|your\s+|all\s+)?models)"};

    if (std::smatch m; std::regex_match(text, m, kInputOnOff)) {
        const std::string on = m[1].matched ? m[1].str() : m[2].str();
        auto used = models_->UseInput(on);
        if (!used) return Sentence(used.error());
        return on == "off" ? std::string{"Okay, your words go straight to the chat model now."}
                           : std::format("Okay, {} tidies your words first again.", SpokenModelName(*used));
    }
    if (auto name = Match(text, kInput).or_else([&] { return Match(text, kInputUse); })) {
        auto used = models_->UseInput(*name);
        if (!used) return Sentence(used.error());
        if (*used == "off") return std::string{"Okay, your words go straight to the chat model now."};
        return Sentence(std::format("{} tidies your words first now", SpokenModelName(*used)));
    }
    if (auto name = Match(text, kImage).or_else([&] { return Match(text, kImageUse); })) {
        auto used = models_->UseImage(*name);
        if (!used) return Sentence(used.error());
        return std::format("Pictures now use {}.", SpokenModelName(*used));
    }
    if (auto name = Match(text, kPersona).or_else([&] { return Match(text, kPersonaUse); })) {
        auto used = models_->UsePersona(*name);
        if (!used) return Sentence(used.error());
        return std::format("Switched to the {} persona.", *used);
    }
    if (auto name = Match(text, kChat).or_else([&] { return Match(text, kChatUse); }).or_else([&] {
            return Match(text, kChatUse2);
        })) {
        auto used = models_->UseChat(*name);
        if (!used) return Sentence(used.error());
        return std::format("Now using {}.", SpokenModelName(*used));
    }
    if (std::regex_match(text, kWhich)) {
        const std::string input = models_->Input();
        return std::format("I'm using {}, and {} for pictures.{}", SpokenModelName(models_->Chat()),
                           SpokenModelName(models_->Image()),
                           input == "off" ? std::string{}
                                          : std::format(" {} tidies your words first.", SpokenModelName(input)));
    }
    if (std::regex_match(text, kList)) {
        auto names = models_->ChatModels();
        if (!names) return Sentence(names.error());
        std::string list;
        for (std::size_t i = 0; i < names->size(); ++i) {
            if (i > 0) list += i + 1 == names->size() ? " and " : ", ";
            list += SpokenModelName((*names)[i]);
        }
        return std::format("I can use {}.", list.empty() ? std::string{"only the current model"} : list);
    }
    return std::nullopt;
}

}  // namespace hc
