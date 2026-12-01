#include "skills/FileSearchSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cctype>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "findfile",
                   .description = "\"find the file budget\": an Explorer search by file name",
                   .summary = "find files",
                   .group = "Your computer",
                   .priority = 86,
                   .make = [](const SkillContext&) { return std::make_unique<FileSearchSkill>(SystemDesktop(), HomeDir()); }});

constexpr std::array<std::string_view, 22> kLeads{
    "find the file called ", "find the file named ", "find the file ",  "find a file called ", "find a file named ",
    "find a file ",          "find files called ",   "find files named ", "find files ",       "find my file ",
    "find the files ",       "find my ",             "search my files for ", "search my computer for ",
    "search the computer for ", "search for the file ", "search for files called ", "search for a file called ",
    "look for the file ",    "look for a file called ", "where is the file ", "where's the file "};

}  // namespace

std::optional<std::string> ParseFileSearch(std::string_view n) {
    std::string s{n};
    bool matched = false;
    for (auto lead : kLeads) {
        if (StripPrefix(s, lead)) {
            matched = true;
            break;
        }
    }
    if (!matched) {
        // "where is my resume file", "where's my tax document"
        for (std::string_view lead : {"where is my ", "where's my ", "where are my "}) {
            if (StripPrefix(s, lead) &&
                (StripSuffix(s, " file") || StripSuffix(s, " files") || StripSuffix(s, " document") ||
                 StripSuffix(s, " documents") || StripSuffix(s, " spreadsheet"))) {
                matched = true;
                break;
            }
        }
    }
    if (!matched) return std::nullopt;
    for (std::string_view tail : {" file", " files", " on my computer", " on the computer", " on this computer"}) {
        StripSuffix(s, tail);
    }
    if (s.starts_with("named ") || s.starts_with("called ")) s.erase(0, s.find(' ') + 1);
    // Only things that can be part of a file name reach the search.
    std::string clean;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '.' || c == '-' || c == '_') clean.push_back(c);
    }
    if (clean.empty() || clean.size() > 80) return std::nullopt;
    // "find my phone", "find my keys": not files.
    if (n.starts_with("find my ") && !n.ends_with(" file") && !n.ends_with(" files") &&
        !AnyWord(clean, {"document", "documents", "spreadsheet", "pdf", "photo", "photos", "picture", "pictures"})) {
        return std::nullopt;
    }
    return clean;
}

std::optional<std::string> FileSearchSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    auto query = ParseFileSearch(n);
    if (!query) return std::nullopt;
    if (auto ok = desktop_->ShowFileSearch(*query, root_); !ok) {
        spdlog::warn("file search: {}", ok.error());
        return "Sorry, I couldn't open a file search.";
    }
    return std::format("Searching your files for {}.", *query);
}

}  // namespace hc
