#pragma once

#include "Skill.hpp"

#include <filesystem>

namespace hc {

/// "note that the plumber comes Tuesday", "take a note: buy milk",
/// "read my notes", "how many notes do I have". Notes are appended to a
/// markdown file (default ~/Documents/HeyComputer/notes.md, --notes-file),
/// one dated bullet each, so they're easy to read and edit by hand.
class NotesSkill final : public ISkill {
public:
    NotesSkill(std::filesystem::path file, ClockSource clock);
    std::string_view Name() const override { return "notes"; }
    std::optional<std::string> Handle(std::string_view request) override;

    [[nodiscard]] const std::filesystem::path& File() const { return file_; }

private:
    std::filesystem::path file_;
    ClockSource clock_;
};

/// What to note, from the original request (keeps its casing), or nullopt.
std::optional<std::string> ParseNoteRequest(std::string_view request);

std::filesystem::path DefaultNotesFile();

}  // namespace hc
