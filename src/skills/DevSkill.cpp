#include "skills/DevSkill.hpp"

#include "Config.hpp"
#include "Paths.hpp"
#include "Utterance.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <format>

namespace hc {
namespace {

namespace fs = std::filesystem;

DevOptions OptionsFrom(const Config& c) {
    DevOptions o;
    o.repo = Setting(c, "dev.repo", AppRoot().string());
    for (const auto& [name, path] : SettingsUnder(c, "dev.repos")) o.repos[NormalizeText(name)] = path;
    std::error_code ec;
    const bool bt = fs::exists(o.repo / "bt.ps1", ec);
#if defined(_WIN32)
    const std::string defaultBuild = bt ? ".\\bt.ps1" : "cmake --build build";
#else
    const std::string defaultBuild = "cmake --build build";
#endif
    o.build = Setting(c, "dev.build", defaultBuild);
    o.test = Setting(c, "dev.test", bt ? o.build : std::string{"ctest --test-dir build --output-on-failure"});
    o.githubRepo = Setting(c, "dev.github-repo");
    return o;
}

HC_REGISTER_SKILL({.name = "dev",
                   .description = "\"run the build\", \"git status\", \"what's failing in CI\", \"open the repo in VS Code\"",
                   .summary = "run builds, git and check CI",
                   .group = "Your computer",
                   .priority = 84,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<DevSkill>(
                           OptionsFrom(c.config),
                           [](const std::vector<std::string>& argv, std::chrono::milliseconds timeout) {
                               return RunProcessOutput(argv, timeout);
                           },
                           SystemDesktop());
                   }});

std::string Plural(long n, std::string_view one, std::string_view many) {
    return std::format("{} {}", n, n == 1 ? one : many);
}

std::string Duration(std::chrono::seconds s) {
    if (s.count() < 90) return Plural(static_cast<long>(s.count()), "second", "seconds");
    return Plural(static_cast<long>((s.count() + 30) / 60), "minute", "minutes");
}

}  // namespace

DevSkill::DevSkill(DevOptions options, RunFn run, std::shared_ptr<Desktop> desktop)
    : options_(std::move(options)), run_(std::move(run)), desktop_(std::move(desktop)) {}

std::string DevSkill::DescribeStatus(std::string_view porcelain) {
    std::string branch;
    long ahead = 0, behind = 0, changed = 0, untracked = 0, conflicts = 0;
    for (std::size_t pos = 0; pos < porcelain.size();) {
        auto nl = porcelain.find('\n', pos);
        if (nl == std::string_view::npos) nl = porcelain.size();
        std::string_view line = porcelain.substr(pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.size() < 2) continue;
        if (line.starts_with("## ")) {
            std::string_view b = line.substr(3);
            if (b.starts_with("No commits yet on ")) b.remove_prefix(18);
            branch = std::string{b.substr(0, std::min(b.find("..."), b.find(' ')))};
            auto number = [&](std::string_view key) -> long {
                const auto k = line.find(key);
                if (k == std::string_view::npos) return 0;
                return std::atol(std::string{line.substr(k + key.size())}.c_str());
            };
            ahead = number("ahead ");
            behind = number("behind ");
            continue;
        }
        const std::string_view xy = line.substr(0, 2);
        if (xy == "??") ++untracked;
        else if (xy == "UU" || xy == "AA" || xy == "DD" || xy[0] == 'U' || xy[1] == 'U') ++conflicts;
        else ++changed;
    }
    std::string out = branch.empty() ? "" : std::format("On {}", branch);
    if (ahead || behind) {
        std::string sync;
        if (ahead) sync = std::format("{} ahead", Plural(ahead, "commit", "commits"));
        if (behind) sync += std::format("{}{} behind", sync.empty() ? "" : " and ", Plural(behind, "commit", "commits"));
        out += (out.empty() ? "" : ", ") + sync;
    }
    out += out.empty() ? "" : ". ";
    if (!changed && !untracked && !conflicts) return out + "Nothing to commit, the working tree is clean.";
    std::vector<std::string> parts;
    if (conflicts) parts.push_back(Plural(conflicts, "file with conflicts", "files with conflicts"));
    if (changed) parts.push_back(Plural(changed, "changed file", "changed files"));
    if (untracked) parts.push_back(Plural(untracked, "untracked file", "untracked files"));
    std::string list;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i) list += i + 1 == parts.size() ? " and " : ", ";
        list += parts[i];
    }
    list[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(list[0])));
    return out + list + ".";
}

std::string DevSkill::GitHubRepoFromRemote(std::string_view remote) {
    std::string r{remote};
    while (!r.empty() && (r.back() == '\n' || r.back() == '\r' || r.back() == ' ' || r.back() == '/')) r.pop_back();
    const auto at = r.find("github.com");
    if (at == std::string::npos) return {};
    r = r.substr(at + 10);
    if (!r.empty() && (r[0] == ':' || r[0] == '/')) r.erase(0, 1);
    if (r.ends_with(".git")) r.resize(r.size() - 4);
    if (std::ranges::count(r, '/') != 1) return {};
    return r;
}

std::string DevSkill::LastError(std::string_view output) {
    std::string best;
    for (std::size_t pos = 0; pos < output.size();) {
        auto nl = output.find('\n', pos);
        if (nl == std::string_view::npos) nl = output.size();
        const std::string line{output.substr(pos, nl - pos)};
        pos = nl + 1;
        const std::string low = NormalizeText(line);
        if (AnyWord(low, {"error", "error:", "failed", "fatal"}) || low.find("error:") != std::string::npos ||
            HasPhrase(low, "tests failed")) {
            best = line;
        }
    }
    // "C:\src\foo\bar.cpp(12,3): error C2065: 'x': undeclared" -> "bar.cpp: error C2065: 'x': undeclared"
    if (const auto colon = best.find(": "); colon != std::string::npos) {
        std::string where = best.substr(0, colon);
        const auto slash = where.find_last_of("/\\");
        if (slash != std::string::npos) where = where.substr(slash + 1);
        if (const auto paren = where.find('('); paren != std::string::npos) where.resize(paren);
        if (const auto c2 = where.find(':'); c2 != std::string::npos && where.find('.') != std::string::npos) where.resize(c2);
        best = where + best.substr(colon);
    }
    while (!best.empty() && (best.back() == '\r' || best.back() == ' ')) best.pop_back();
    if (best.size() > 160) best = best.substr(0, 160);
    return best;
}

fs::path DevSkill::RepoFor(std::string_view n) const {
    for (const auto& [name, path] : options_.repos) {
        if (HasPhrase(n, name)) return path;
    }
    return options_.repo;
}

std::vector<std::string> DevSkill::InRepo(const fs::path& repo, const std::string& command) const {
#if defined(_WIN32)
    std::string quoted = repo.string();
    for (std::size_t i = 0; (i = quoted.find('\'', i)) != std::string::npos; i += 2) quoted.insert(i, "'");
    return {"powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command",
            std::format("Set-Location -LiteralPath '{}'; {} 2>&1; exit $LASTEXITCODE", quoted, command)};
#else
    std::string quoted = repo.string();
    for (std::size_t i = 0; (i = quoted.find('\'', i)) != std::string::npos; i += 4) quoted.replace(i, 1, "'\\''");
    return {"sh", "-c", std::format("cd '{}' && ({}) 2>&1", quoted, command)};
#endif
}

std::string DevSkill::StartRun(const fs::path& repo, const std::string& command, std::string_view what) {
    if (background_.Busy()) return "I'm still running the last one.";
    const std::string name = repo.filename().string();
    background_.Start([run = run_, argv = InRepo(repo, command), what = std::string{what}, name] {
        const auto start = std::chrono::steady_clock::now();
        auto r = run(argv, std::chrono::minutes{30});
        const auto took = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start);
        if (!r) return std::format("I couldn't run the {} for {}: {}.", what, name, r.error());
        if (r->exitCode == 0) return std::format("The {} for {} passed, in {}.", what, name, Duration(took));
        const std::string err = LastError(r->out);
        return err.empty() ? std::format("The {} for {} failed after {}.", what, name, Duration(took))
                           : std::format("The {} for {} failed. The last error was: {}", what, name, err);
    });
    return std::format("Running the {} for {}. I'll tell you how it goes.", what, name);
}

std::string DevSkill::Ci(const fs::path& repo) {
    std::string slug = options_.githubRepo;
    if (slug.empty()) {
        auto remote = run_({"git", "-C", repo.string(), "remote", "get-url", "origin"}, std::chrono::seconds{10});
        if (remote && remote->exitCode == 0) slug = GitHubRepoFromRemote(remote->out);
    }
    if (slug.empty()) return "I couldn't tell which GitHub repository this is. Set dev github-repo in hey-computer.json.";
    auto list = run_({"gh", "run", "list", "-R", slug, "--limit", "10", "--json",
                      "databaseId,status,conclusion,name,headBranch,displayTitle"},
                     std::chrono::seconds{20});
    if (!list) return "I need the GitHub command line for that. Install gh and run gh auth login.";
    if (list->exitCode != 0) return "The GitHub command line couldn't list the runs. Try gh auth login.";
    const auto runs = nlohmann::json::parse(list->out, nullptr, false);
    if (runs.is_discarded() || !runs.is_array() || runs.empty()) return std::format("{} has no CI runs.", slug);
    const auto& latest = runs.front();
    const std::string title = latest.value("displayTitle", std::string{});
    const std::string workflow = latest.value("name", std::string{});
    const std::string status = latest.value("status", std::string{});
    const std::string conclusion = latest.value("conclusion", std::string{});
    if (status != "completed") return std::format("CI is still running {} for \"{}\".", workflow, title);
    if (conclusion == "success") return std::format("CI is green. The latest run, {}, passed.", workflow);
    // Which jobs and steps failed?
    const std::string id = std::to_string(latest.value("databaseId", 0LL));
    std::vector<std::string> failed;
    if (auto view = run_({"gh", "run", "view", id, "-R", slug, "--json", "jobs"}, std::chrono::seconds{20});
        view && view->exitCode == 0) {
        const auto j = nlohmann::json::parse(view->out, nullptr, false);
        if (!j.is_discarded() && j.contains("jobs") && j["jobs"].is_array()) {
            for (const auto& job : j["jobs"]) {
                if (job.value("conclusion", std::string{}) != "failure") continue;
                std::string step;
                if (job.contains("steps") && job["steps"].is_array()) {
                    for (const auto& s : job["steps"]) {
                        if (s.value("conclusion", std::string{}) == "failure") {
                            step = s.value("name", std::string{});
                            break;
                        }
                    }
                }
                const std::string jobName = job.value("name", std::string{"a job"});
                failed.push_back(step.empty() ? jobName : std::format("{} at the step {}", jobName, step));
            }
        }
    }
    std::string out = std::format("The latest CI run, {} for \"{}\", {}.", workflow, title,
                                  conclusion.empty() ? "didn't finish" : conclusion == "failure" ? "failed" : conclusion);
    if (!failed.empty()) {
        out += " It failed in ";
        for (std::size_t i = 0; i < failed.size() && i < 3; ++i) out += (i ? ", and " : "") + failed[i];
        out += ".";
    }
    return out;
}

std::optional<std::string> DevSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    const fs::path repo = RepoFor(n);

    if (AnyPhrase(n, {"git status", "what's changed in the repo", "any uncommitted changes", "uncommitted changes",
                      "what have i changed", "status of the repo", "repo status"})) {
        auto r = run_({"git", "-C", repo.string(), "status", "--porcelain=v1", "-b"}, std::chrono::seconds{15});
        if (!r) return "I couldn't run git. Is it installed?";
        if (r->exitCode != 0) return std::format("{} isn't a git repository.", repo.filename().string());
        return DescribeStatus(r->out);
    }
    if (AnyPhrase(n, {"failing in ci", "failing in the ci", "failed in ci", "ci status", "the ci", "ci passing",
                      "ci green", "is ci", "how's ci", "how is ci", "build green", "github actions", "the pipeline"})) {
        return Ci(repo);
    }
    if (AnyPhrase(n, {"run the build", "start the build", "kick off a build", "kick off the build", "build the project",
                      "build the repo", "build the code", "do a build", "run a build", "compile the project",
                      "build it"})) {
        return StartRun(repo, options_.build, "build");
    }
    if (AnyPhrase(n, {"run the tests", "run tests", "run the test suite", "run the unit tests", "test the project"})) {
        return StartRun(repo, options_.test, "tests");
    }
    if (AnyPhrase(n, {"in vs code", "in vscode", "in visual studio code", "in code"}) &&
        AnyWord(n, {"open", "show", "launch", "start"}) &&
        AnyWord(n, {"repo", "repository", "project", "code", "codebase", "folder", "source"})) {
        // VS Code's own URI scheme opens a folder without a shell.
        std::string path = fs::absolute(repo).generic_string();
        if (!path.starts_with('/')) path.insert(0, "/");
        if (auto ok = desktop_->OpenUri("vscode://file" + path); !ok) {
            spdlog::warn("vs code: {}", ok.error());
            return "Sorry, I couldn't open VS Code.";
        }
        return std::format("Opening {} in VS Code.", repo.filename().string());
    }
    return std::nullopt;
}

}  // namespace hc
