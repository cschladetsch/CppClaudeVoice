#pragma once

#include "Http.hpp"

#include <chrono>
#include <ctime>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

struct Config;

/// Something the assistant answers or does itself, before (and instead of)
/// asking the LLM: the time, the weather, timers, volume, opening things.
/// Local models such as deepseek-r1 have no tool calling, so requests are
/// matched by each skill's own rules, Alexa style, and only what no skill
/// claims goes to the model.
///
/// A built-in skill is one .cpp under src/skills/ that registers itself with
/// HC_REGISTER_SKILL. Out-of-tree skills are DLLs/shared objects speaking the
/// C ABI in HeyPlugin.h (see Plugins.hpp).
class ISkill {
public:
    virtual ~ISkill() = default;
    [[nodiscard]] virtual std::string_view Name() const = 0;
    /// nullopt: not for this skill. Otherwise the sentence to speak.
    [[nodiscard]] virtual std::optional<std::string> Handle(std::string_view request) = 0;
    /// Things to announce now without being asked (a timer going off).
    /// Called from the listening loop, possibly on another thread.
    [[nodiscard]] virtual std::vector<std::string> Poll() { return {}; }
};

/// Text fetcher used by skills that need the network (swapped out in tests).
using FetchFn = std::function<std::expected<std::string, std::string>(const std::string& url)>;
FetchFn DefaultFetch();

/// A full HTTP request, for APIs that need a method, headers or a body
/// (Spotify, Home Assistant, Google). Swapped out in tests.
struct WebRequest {
    std::string method = "GET";
    std::string url;
    std::vector<Header> headers;
    std::string body;
};
using WebFn = std::function<std::expected<HttpResponse, std::string>(const WebRequest&)>;
WebFn DefaultWeb();

/// Wall clock plus local-time conversion (both swapped out in tests).
struct ClockSource {
    std::function<std::chrono::system_clock::time_point()> now;
    std::function<std::tm(std::chrono::system_clock::time_point)> local;
    static ClockSource System();
};

/// One row of --list-skills: every built-in skill and plugin, on or off.
struct SkillListing {
    int priority = 50;
    std::string name;
    std::string description;
    std::string origin;  // "built-in" or the plugin's file name
    bool enabled = true;
    std::string summary{};  // spoken by "help": "set timers" (empty: not listed)
    std::string group{};    // spoken by "help": "Everyday", "Your computer", ...
};

/// What a skill factory gets to build its skill from.
struct SkillContext {
    const Config& config;
    FetchFn fetch;
    ClockSource clock;
    WebFn web = DefaultWeb();
    /// Every enabled skill of the session, built-ins and plugins, in priority
    /// order. Filled by BuildSkills once all skills are made (so the help skill
    /// can describe the plugins too); null outside BuildSkills.
    std::shared_ptr<const std::vector<SkillListing>> catalog;
    /// What the person asked to be remembered, shared with the LLM backend.
    std::shared_ptr<class Memory> memory{};
    /// The chat and picture models in use, switchable while the app runs; null in most tests.
    std::shared_ptr<class ModelPicker> models{};
};

/// Built-in skill kinds, populated by HC_REGISTER_SKILL at static-init time.
struct SkillInfo {
    std::string name;         // used by --skills / --disable-skills
    std::string description;  // shown by --list-skills; its "quoted phrases" are spoken by "help with ..."
    std::string summary{};    // what "help" says it does, finishing "I can ...": "set timers"
    std::string group{};      // where "help" lists it: "Everyday", "Music and sound", ...
    int priority = 50;        // lower runs first
    std::function<std::unique_ptr<ISkill>(const SkillContext&)> make;
};

class SkillRegistry {
public:
    static bool Add(SkillInfo info);
    /// Sorted by priority, then name.
    [[nodiscard]] static std::vector<const SkillInfo*> All();
    [[nodiscard]] static const SkillInfo* Find(std::string_view name);
};

#define HC_SKILL_CONCAT2(a, b) a##b
#define HC_SKILL_CONCAT(a, b) HC_SKILL_CONCAT2(a, b)
/// In a skill's .cpp: HC_REGISTER_SKILL({.name = "timer", .description = ..., .priority = 30, .make = ...});
#define HC_REGISTER_SKILL(...) \
    [[maybe_unused]] static const bool HC_SKILL_CONCAT(hcSkillRegistered_, __LINE__) = ::hc::SkillRegistry::Add(__VA_ARGS__)

struct SkillTool;

/// The skills of one session, asked in priority order.
class SkillSet {
public:
    void Add(std::unique_ptr<ISkill> skill, int priority, std::string description = {});
    /// First skill that claims the request answers it.
    [[nodiscard]] std::optional<std::string> Handle(std::string_view request);
    /// Asks one skill by name; nullopt if there's no such skill or it declines.
    [[nodiscard]] std::optional<std::string> HandleWith(std::string_view name, std::string_view request);
    /// Every skill as a tool a model can call (SkillRouter).
    [[nodiscard]] std::vector<SkillTool> Tools() const;
    [[nodiscard]] std::vector<std::string> Poll();
    [[nodiscard]] std::size_t Size() const { return skills_.size(); }
    [[nodiscard]] std::vector<std::string> Names() const;

private:
    struct Entry {
        int priority;
        std::unique_ptr<ISkill> skill;
        std::string description{};
    };
    std::vector<Entry> skills_;
};

/// Is a skill enabled by --skills / --disable-skills / --no-skills?
bool SkillEnabled(const Config& config, std::string_view name);

/// Every enabled built-in skill, plus the plugins in config.pluginDir (or
/// the default plugin directory).
/// memory: the facts to share with the LLM; null keeps them in memory only
/// for this session (StateFileFor(config, "memory.json") makes them last).
/// models: what "switch model to ..." and the image skill use; null = fixed models.
SkillSet BuildSkills(const Config& config, FetchFn fetch = DefaultFetch(), ClockSource clock = ClockSource::System(),
                     std::shared_ptr<class Memory> memory = nullptr, std::shared_ptr<class ModelPicker> models = nullptr);

/// For --list-skills: built-ins and plugins, with priority and on/off.
std::string DescribeSkills(const Config& config);

/// A built-in skill as a listing row.
SkillListing BuiltInListing(const SkillInfo& info, bool enabled);
/// In the order they are asked (lower priority first). Loads the plugins to read them.
std::vector<SkillListing> ListSkills(const Config& config);

}  // namespace hc
