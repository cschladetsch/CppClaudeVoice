#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"

#include <filesystem>
#include <memory>

namespace hc {

/// "find the file budget", "find files named invoice", "where is my resume
/// file": opens an Explorer search by file name under your home folder.
/// (Web searches, "search for ...", are the open skill's.)
class FileSearchSkill final : public ISkill {
public:
    FileSearchSkill(std::shared_ptr<Desktop> desktop, std::filesystem::path root)
        : desktop_(std::move(desktop)), root_(std::move(root)) {}
    std::string_view Name() const override { return "findfile"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::shared_ptr<Desktop> desktop_;
    std::filesystem::path root_;
};

/// The name to look for, or nullopt.
std::optional<std::string> ParseFileSearch(std::string_view normalizedRequest);

}  // namespace hc
