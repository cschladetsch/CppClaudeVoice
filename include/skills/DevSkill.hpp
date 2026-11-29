#pragma once

#include "Desktop.hpp"
#include "Process.hpp"
#include "Skill.hpp"
#include "skills/Background.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace hc {

struct DevOptions {
    std::filesystem::path repo;                           // dev.repo (default: this app's own repository)
    std::map<std::string, std::filesystem::path> repos;   // dev.repos.<name>: "git status for <name>"
    std::string build;                                    // dev.build: a shell command run in the repo
    std::string test;                                     // dev.test
    std::string githubRepo;                               // dev.github-repo "owner/name" (default: from origin)
};

/// Developer helpers for a repository: "run the build" and "run the tests"
/// (spoken pass/fail when done), "git status", "what's failing in CI"
/// (GitHub Actions through the gh CLI) and "open the repo in VS Code".
class DevSkill final : public ISkill {
public:
    using RunFn = std::function<std::expected<ProcessOutput, std::string>(const std::vector<std::string>& argv,
                                                                         std::chrono::milliseconds timeout)>;
    DevSkill(DevOptions options, RunFn run, std::shared_ptr<Desktop> desktop);
    std::string_view Name() const override { return "dev"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override { return background_.Take(); }
    void Wait() { background_.Wait(); }

    /// "## master...origin/master [ahead 2]\n M a.cpp\n?? b" -> "On master, 2 commits ahead. ..."
    static std::string DescribeStatus(std::string_view porcelain);
    /// "git@github.com:me/repo.git" / "https://github.com/me/repo" -> "me/repo"; "" if not GitHub.
    static std::string GitHubRepoFromRemote(std::string_view remote);
    /// The last error-looking line of build output, shortened for speech.
    static std::string LastError(std::string_view output);

private:
    std::filesystem::path RepoFor(std::string_view normalized) const;
    std::vector<std::string> InRepo(const std::filesystem::path& repo, const std::string& command) const;
    std::string Ci(const std::filesystem::path& repo);
    std::string StartRun(const std::filesystem::path& repo, const std::string& command, std::string_view what);

    DevOptions options_;
    RunFn run_;
    std::shared_ptr<Desktop> desktop_;
    BackgroundAnswer background_;
};

}  // namespace hc
