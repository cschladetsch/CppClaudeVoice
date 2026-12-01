#include "skills/NotesSkill.hpp"

#include "Config.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cctype>
#include <format>
#include <fstream>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "notes",
                   .description = "\"note that ...\", \"read my notes\" (a markdown file)",
                   .summary = "take notes and read them back",
                   .group = "Everyday",
                   .priority = 35,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<NotesSkill>(c.config.notesFile.value_or(DefaultNotesFile()), c.clock);
                   }});

constexpr std::array<std::string_view, 16> kNotePrefixes{
    "make a note that ", "make a note of ", "make a note ", "take a note that ", "take a note of ", "take a note ",
    "write down that ",  "write down ",     "jot down ",    "add a note that ", "add a note ",      "note down ",
    "new note ",         "note that ",      "note ",        "notes "};

std::string Lower(std::string_view s) {
    std::string out;
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

std::string Trim(std::string_view s, std::string_view chars = " \t\r\n,:;-") {
    const auto b = s.find_first_not_of(chars);
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return std::string{s.substr(b, e - b + 1)};
}

std::vector<std::string> ReadNotes(const std::filesystem::path& file) {
    std::vector<std::string> notes;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        if (!line.starts_with("- ")) continue;
        std::string text = line.substr(2);
        // "- 2026-11-29 15:04 buy milk": drop the stamp when reading aloud.
        if (text.size() > 17 && std::isdigit(static_cast<unsigned char>(text[0])) && text[4] == '-' && text[16] == ' ') {
            text.erase(0, 17);
        }
        if (!text.empty()) notes.push_back(std::move(text));
    }
    return notes;
}

std::string Sentence(std::string s) {
    if (!s.empty() && !std::ispunct(static_cast<unsigned char>(s.back()))) s += '.';
    return s;
}

}  // namespace

std::filesystem::path DefaultNotesFile() {
#if defined(_WIN32)
    auto home = GetEnv("USERPROFILE");
#else
    auto home = GetEnv("HOME");
#endif
    return std::filesystem::path{home.value_or(".")} / "Documents" / "HeyComputer" / "notes.md";
}

std::optional<std::string> ParseNoteRequest(std::string_view request) {
    std::string raw = Trim(request, " \t\r\n");
    std::string low = Lower(raw);
    for (std::string_view lead : {"please ", "can you ", "could you ", "would you ", "computer ", "ok ", "okay "}) {
        if (low.starts_with(lead)) {
            raw.erase(0, lead.size());
            low.erase(0, lead.size());
        }
    }
    // Whisper often writes "Note: buy milk" or "Note, buy milk".
    for (char& c : low) {
        if (c == ':' || c == ',' || c == '.') c = ' ';
    }
    low += ' ';  // so a bare "take a note" matches "take a note "
    raw += ' ';
    for (auto p : kNotePrefixes) {
        // Match on the lowered copy, cut the original at the same offset.
        std::string collapsed;
        std::size_t used = 0;
        for (; used < low.size() && collapsed.size() < p.size(); ++used) {
            const char c = low[used];
            if (c == ' ' && (collapsed.empty() || collapsed.back() == ' ')) continue;
            collapsed.push_back(c);
        }
        if (collapsed != p) continue;
        if (p == "note " && (low.starts_with("note to self") )) {
            return Trim(std::string_view{raw}.substr(std::min(raw.size(), std::size_t{12})));
        }
        std::string text = Trim(std::string_view{raw}.substr(used));
        if (text.ends_with('.')) text.pop_back();
        return text;
    }
    return std::nullopt;
}

NotesSkill::NotesSkill(std::filesystem::path file, ClockSource clock) : file_(std::move(file)), clock_(std::move(clock)) {}

std::optional<std::string> NotesSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);

    if (OneOf(n, {"read my notes", "read me my notes", "read the notes", "read notes", "what are my notes",
                  "what's in my notes", "what is in my notes", "my notes", "what notes do i have", "list my notes",
                  "read back my notes", "what did i note"})) {
        const auto notes = ReadNotes(file_);
        if (notes.empty()) return "You don't have any notes yet.";
        constexpr std::size_t kRead = 5;
        std::string out = notes.size() == 1 ? "You have one note: " : std::format("You have {} notes. ", notes.size());
        if (notes.size() > kRead) out += std::format("The latest {}: ", kRead);
        for (std::size_t i = notes.size() > kRead ? notes.size() - kRead : 0; i < notes.size(); ++i) {
            out += Sentence(notes[i]) + " ";
        }
        out.pop_back();
        return out;
    }
    if (OneOf(n, {"how many notes do i have", "how many notes have i got", "how many notes"})) {
        const auto count = ReadNotes(file_).size();
        if (count == 0) return "You don't have any notes yet.";
        return count == 1 ? std::string{"You have one note."} : std::format("You have {} notes.", count);
    }

    auto text = ParseNoteRequest(request);
    if (!text) return std::nullopt;
    if (text->empty()) return "What should the note say? Say \"note that\", then the note.";

    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    const bool fresh = !std::filesystem::exists(file_, ec);
    std::ofstream out(file_, std::ios::app | std::ios::binary);
    if (!out) {
        spdlog::error("notes: cannot write {}", file_.string());
        return "Sorry, I couldn't save that note.";
    }
    const std::tm t = clock_.local(clock_.now());
    if (fresh) out << "# Notes\n\n";
    out << std::format("- {:04}-{:02}-{:02} {:02}:{:02} {}\n", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
                       t.tm_min, *text);
    if (!out) return "Sorry, I couldn't save that note.";
    spdlog::info("note saved to {}", file_.string());
    return "Noted.";
}

}  // namespace hc
