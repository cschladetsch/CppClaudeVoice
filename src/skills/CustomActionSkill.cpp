#include "skills/CustomActionSkill.hpp"

#include "Paths.hpp"

#include "Config.hpp"
#include "Process.hpp"
#include "Utterance.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <format>
#include <fstream>
#include <sstream>

namespace hc {
namespace {

constexpr std::string_view kCapture = "{text}";

std::string Substitute(std::string text, std::string_view value) {
    for (std::size_t p; (p = text.find(kCapture)) != std::string::npos;) text.replace(p, kCapture.size(), value);
    return text;
}

HC_REGISTER_SKILL({.name = "actions",
                   .description = "your own phrases -> PowerShell, from actions.json in the repo root",
                   .summary = "run your own custom commands",
                   .group = "Your computer",
                   .priority = 10,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<CustomActionSkill>(c.config.actionsFile.value_or(DefaultActionsFile()));
                   }});

}  // namespace

std::expected<std::vector<CustomAction>, std::string> ParseCustomActions(std::string_view text) {
    const auto j = nlohmann::json::parse(text, nullptr, false, /*ignore_comments=*/true);
    if (j.is_discarded()) return std::unexpected("not valid JSON");
    const auto& list = j.is_object() && j.contains("actions") ? j["actions"] : j;
    if (!list.is_array()) return std::unexpected("expected {\"actions\": [...]}");

    std::vector<CustomAction> out;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& e = list[i];
        auto where = [&](std::string_view what) { return std::format("action {}: {}", i + 1, what); };
        if (!e.is_object()) return std::unexpected(where("must be an object"));
        CustomAction a;
        if (auto p = e.find("phrases"); p != e.end() && p->is_array()) {
            for (const auto& s : *p) {
                if (!s.is_string()) return std::unexpected(where("phrases must be strings"));
                a.phrases.push_back(s.get<std::string>());
            }
        } else if (auto one = e.find("phrase"); one != e.end() && one->is_string()) {
            a.phrases.push_back(one->get<std::string>());
        }
        if (a.phrases.empty()) return std::unexpected(where("needs \"phrase\" or \"phrases\""));
        for (const auto& ph : a.phrases) {
            const auto first = ph.find(kCapture);
            if (first != std::string::npos && ph.find(kCapture, first + 1) != std::string::npos) {
                return std::unexpected(where("a phrase can have only one {text}"));
            }
            if (NormalizeText(Substitute(ph, "")).empty()) return std::unexpected(where("empty phrase"));
        }
        if (auto c = e.find("command"); c != e.end() && c->is_string()) a.command = c->get<std::string>();
        if (a.command.empty()) return std::unexpected(where("needs a \"command\""));
        a.say = e.value("say", std::string{"Done."});
        a.console = e.value("console", false);
        out.push_back(std::move(a));
    }
    return out;
}

std::optional<std::string> MatchPhrase(std::string_view phrase, std::string_view request) {
    const auto cap = phrase.find(kCapture);
    if (cap == std::string_view::npos) {
        if (NormalizeText(phrase) == request) return std::string{};
        return std::nullopt;
    }
    const std::string before = NormalizeText(phrase.substr(0, cap));
    const std::string after = NormalizeText(phrase.substr(cap + kCapture.size()));
    std::string_view rest = request;
    if (!before.empty()) {
        if (!rest.starts_with(before) || rest.size() <= before.size() || rest[before.size()] != ' ') return std::nullopt;
        rest.remove_prefix(before.size() + 1);
    }
    if (!after.empty()) {
        if (!rest.ends_with(after) || rest.size() <= after.size() || rest[rest.size() - after.size() - 1] != ' ') {
            return std::nullopt;
        }
        rest.remove_suffix(after.size() + 1);
    }
    if (rest.empty()) return std::nullopt;
    return std::string{rest};
}

std::vector<std::string> PowerShellCommand(std::string_view command, bool console) {
#if defined(_WIN32)
    std::vector<std::string> argv{"powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass"};
    if (console) argv.emplace_back("-NoExit");
    else argv.insert(argv.end(), {"-NonInteractive", "-WindowStyle", "Hidden"});
#else
    std::vector<std::string> argv{"pwsh", "-NoProfile"};
    if (!console) argv.emplace_back("-NonInteractive");
#endif
    argv.emplace_back("-Command");
    argv.emplace_back(command);
    return argv;
}

std::filesystem::path DefaultActionsFile() { return SettingsFile("actions.json"); }

void CustomActionSkill::Reload() {
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file_, ec);
    if (ec) {
        if (!actions_.empty()) spdlog::info("custom actions: {} is gone", file_.string());
        actions_.clear();
        loadedAt_ = {};
        return;
    }
    if (stamp == loadedAt_) return;
    loadedAt_ = stamp;

    std::ifstream in(file_, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    auto parsed = ParseCustomActions(text.str());
    if (!parsed) {
        // Keep the previous good set; a half-saved edit shouldn't wipe it.
        spdlog::error("custom actions: {}: {}", file_.string(), parsed.error());
        return;
    }
    actions_ = std::move(*parsed);
    spdlog::info("custom actions: {} loaded from {}", actions_.size(), file_.string());
}

std::optional<std::string> CustomActionSkill::Handle(std::string_view request) {
    Reload();
    if (actions_.empty()) return std::nullopt;
    const std::string n = NormalizeRequest(request);
    for (const auto& a : actions_) {
        for (const auto& phrase : a.phrases) {
            auto captured = MatchPhrase(phrase, n);
            if (!captured) continue;
            // Spoken text reaches the command only as data, never as code.
            SetEnv("HEY_TEXT", *captured);
            auto argv = PowerShellCommand(a.command, a.console);
            spdlog::debug("custom action '{}': {}", phrase, a.command);
            auto rc = RunProcess(argv, {.stdinFile = std::nullopt, .quiet = !a.console, .wait = false,
                                        .newConsole = a.console});
            if (!rc) {
                spdlog::error("custom action '{}': {}", phrase, rc.error());
                return "Sorry, that command didn't start.";
            }
            return Substitute(a.say, *captured);
        }
    }
    return std::nullopt;
}

}  // namespace hc
