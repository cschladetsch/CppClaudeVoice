#include "Skill.hpp"

#include "Config.hpp"
#include "Http.hpp"
#include "Memory.hpp"
#include "Plugins.hpp"
#include "SkillRouter.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <format>
#include <map>
#include <ranges>

namespace hc {
namespace {

std::vector<SkillInfo>& Registry() {
    static std::vector<SkillInfo> registry;  // function-local: safe during static init
    return registry;
}

}  // namespace

SkillListing BuiltInListing(const SkillInfo& info, bool enabled) {
    return {.priority = info.priority,
            .name = info.name,
            .description = info.description,
            .origin = "built-in",
            .enabled = enabled,
            .summary = info.summary,
            .group = info.group};
}

bool SkillRegistry::Add(SkillInfo info) {
    Registry().push_back(std::move(info));
    return true;
}

std::vector<const SkillInfo*> SkillRegistry::All() {
    std::vector<const SkillInfo*> out;
    for (const auto& s : Registry()) out.push_back(&s);
    std::ranges::sort(out, [](const SkillInfo* a, const SkillInfo* b) {
        return a->priority != b->priority ? a->priority < b->priority : a->name < b->name;
    });
    return out;
}

const SkillInfo* SkillRegistry::Find(std::string_view name) {
    const auto it = std::ranges::find(Registry(), name, &SkillInfo::name);
    return it == Registry().end() ? nullptr : &*it;
}

void SkillSet::Add(std::unique_ptr<ISkill> skill, int priority, std::string description) {
    const auto pos = std::ranges::upper_bound(skills_, priority, {}, &Entry::priority);
    skills_.insert(pos, Entry{.priority = priority, .skill = std::move(skill), .description = std::move(description)});
}

std::optional<std::string> SkillSet::HandleWith(std::string_view name, std::string_view request) {
    for (auto& e : skills_) {
        if (e.skill->Name() == name) return e.skill->Handle(request);
    }
    return std::nullopt;
}

std::vector<SkillTool> SkillSet::Tools() const {
    std::vector<SkillTool> out;
    for (const auto& e : skills_) {
        out.push_back({.name = std::string{e.skill->Name()},
                       .description = e.description.empty() ? std::string{e.skill->Name()} : e.description});
    }
    return out;
}

std::optional<std::string> SkillSet::Handle(std::string_view request) {
    for (auto& e : skills_) {
        if (auto said = e.skill->Handle(request)) {
            spdlog::debug("skill '{}' handled '{}'", e.skill->Name(), request);
            return said;
        }
    }
    return std::nullopt;
}

std::vector<std::string> SkillSet::Poll() {
    std::vector<std::string> out;
    for (auto& e : skills_) {
        for (auto& line : e.skill->Poll()) out.push_back(std::move(line));
    }
    return out;
}

std::vector<std::string> SkillSet::Names() const {
    std::vector<std::string> out;
    for (const auto& e : skills_) out.emplace_back(e.skill->Name());
    return out;
}

FetchFn DefaultFetch() {
    return [](const std::string& url) { return HttpGetText(url, std::chrono::seconds{8}); };
}

WebFn DefaultWeb() {
    return [](const WebRequest& r) {
        return HttpRequest(r.method, r.url, r.headers, r.body, std::chrono::seconds{10});
    };
}

ClockSource ClockSource::System() {
    return ClockSource{
        .now = [] { return std::chrono::system_clock::now(); },
        .local =
            [](std::chrono::system_clock::time_point tp) {
                const std::time_t t = std::chrono::system_clock::to_time_t(tp);
                std::tm out{};
#if defined(_WIN32)
                localtime_s(&out, &t);
#else
                localtime_r(&t, &out);
#endif
                return out;
            },
    };
}

bool SkillEnabled(const Config& config, std::string_view name) {
    if (!config.skills) return false;
    if (std::ranges::contains(config.disabledSkills, name)) return false;
    return config.onlySkills.empty() || std::ranges::contains(config.onlySkills, name);
}

SkillSet BuildSkills(const Config& config, FetchFn fetch, ClockSource clock, std::shared_ptr<Memory> memory,
                     std::shared_ptr<ModelPicker> models) {
    SkillSet set;
    if (!config.skills) return set;
    auto catalog = std::make_shared<std::vector<SkillListing>>();
    if (!memory) memory = std::make_shared<Memory>();
    const SkillContext ctx{.config = config,
                           .fetch = std::move(fetch),
                           .clock = std::move(clock),
                           .catalog = catalog,
                           .memory = std::move(memory),
                           .models = std::move(models)};
    for (const SkillInfo* info : SkillRegistry::All()) {
        if (!SkillEnabled(config, info->name)) continue;
        if (auto skill = info->make(ctx)) {
            set.Add(std::move(skill), info->priority, info->description);
            catalog->push_back(BuiltInListing(*info, true));
        }
    }
    for (auto& plugin : LoadPlugins(config.pluginDir.value_or(DefaultPluginDir()), config)) {
        if (!SkillEnabled(config, plugin.name)) continue;
        if (SkillRegistry::Find(plugin.name) != nullptr) {
            spdlog::warn("plugin {} uses the built-in name '{}'; skipped", plugin.file.string(), plugin.name);
            continue;
        }
        spdlog::info("plugin: {} ({})", plugin.name, plugin.file.filename().string());
        catalog->push_back({.priority = plugin.priority,
                            .name = plugin.name,
                            .description = plugin.description,
                            .origin = plugin.file.filename().string(),
                            .group = "Plugins"});
        set.Add(std::move(plugin.skill), plugin.priority, plugin.description);
    }
    std::ranges::stable_sort(*catalog, {}, &SkillListing::priority);
    spdlog::debug("skills: {}", [&] {
        std::string s;
        for (const auto& n : set.Names()) s += (s.empty() ? "" : ", ") + n;
        return s;
    }());
    return set;
}

std::vector<SkillListing> ListSkills(const Config& config) {
    std::vector<SkillListing> rows;
    for (const SkillInfo* s : SkillRegistry::All()) {
        rows.push_back(BuiltInListing(*s, SkillEnabled(config, s->name)));
    }
    for (const auto& p : LoadPlugins(config.pluginDir.value_or(DefaultPluginDir()), config)) {
        rows.push_back({.priority = p.priority,
                        .name = p.name,
                        .description = p.description,
                        .origin = p.file.filename().string(),
                        .enabled = SkillEnabled(config, p.name),
                        .group = "Plugins"});
    }
    std::ranges::stable_sort(rows, {}, &SkillListing::priority);
    return rows;
}

std::string DescribeSkills(const Config& config) {
    std::string out = "Skills, in the order they are asked (lower priority first):\n";
    const auto dir = config.pluginDir.value_or(DefaultPluginDir());
    for (const auto& r : ListSkills(config)) {
        out += std::format("  {:>3}  {:<10} {:<4} {}  [{}]\n", r.priority, r.name, r.enabled ? "on" : "off",
                           r.description, r.origin);
    }
    out += std::format("Plugin directory: {}\n", dir.string());
    return out;
}

}  // namespace hc
