#include "Actions.hpp"

#include "Config.hpp"
#include "Process.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <format>
#include <ranges>

#if defined(_WIN32)
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace hc {
namespace {

// --------------------------------------------------------------------------
// Allowlists

struct Alias {
    std::string_view spoken;
    std::string_view id;
    std::string_view label;
};

constexpr std::array kExplorer{"explorer", "file explorer", "windows explorer", "files", "file manager",
                               "finder", "my computer", "this pc"};

constexpr std::array<Alias, 11> kFolders{{
    {"documents", "documents", "your Documents folder"},
    {"downloads", "downloads", "your Downloads folder"},
    {"desktop", "desktop", "your Desktop folder"},
    {"pictures", "pictures", "your Pictures folder"},
    {"photos", "pictures", "your Pictures folder"},
    {"music", "music", "your Music folder"},
    {"videos", "videos", "your Videos folder"},
    {"movies", "videos", "your Videos folder"},
    {"home", "home", "your home folder"},
    {"home folder", "home", "your home folder"},
    {"user folder", "home", "your home folder"},
}};

constexpr std::array<Alias, 15> kApps{{
    {"notepad", "notepad", "Notepad"},
    {"text editor", "notepad", "a text editor"},
    {"calculator", "calculator", "the calculator"},
    {"calc", "calculator", "the calculator"},
    {"paint", "paint", "Paint"},
    {"terminal", "terminal", "a terminal"},
    {"command prompt", "cmd", "a command prompt"},
    {"powershell", "powershell", "PowerShell"},
    {"task manager", "taskmanager", "Task Manager"},
    {"settings", "settings", "Settings"},
    {"control panel", "controlpanel", "the Control Panel"},
    {"browser", "browser", "your browser"},
    {"web browser", "browser", "your browser"},
    {"snipping tool", "snipping", "the Snipping Tool"},
    {"clock", "clock", "the clock"},
}};

constexpr std::array<Alias, 14> kSites{{
    {"youtube", "https://www.youtube.com", "YouTube"},
    {"google", "https://www.google.com", "Google"},
    {"gmail", "https://mail.google.com", "Gmail"},
    {"google maps", "https://maps.google.com", "Google Maps"},
    {"maps", "https://maps.google.com", "Google Maps"},
    {"github", "https://github.com", "GitHub"},
    {"wikipedia", "https://en.wikipedia.org", "Wikipedia"},
    {"reddit", "https://www.reddit.com", "Reddit"},
    {"netflix", "https://www.netflix.com", "Netflix"},
    {"spotify", "https://open.spotify.com", "Spotify"},
    {"the news", "https://news.google.com", "Google News"},
    {"news", "https://news.google.com", "Google News"},
    {"anthropic", "https://anthropic.ai", "Anthropic"},
    {"stack overflow", "https://stackoverflow.com", "Stack Overflow"},
}};

constexpr std::array<std::string_view, 9> kOpenVerbs{"open up ", "bring up ", "show me ", "go to ", "open ",
                                                     "launch ", "start ", "show ", "run "};
constexpr std::array<std::string_view, 6> kSearchVerbs{"search the web for ", "search google for ", "search for ",
                                                       "look up ", "google ", "search "};
constexpr std::array<std::string_view, 5> kArticles{"the ", "my ", "a ", "an ", "up "};

/// Words that make "open/show/start X" a question for the LLM rather than a
/// command: "show me how to tie a tie", "start a story about dragons".
constexpr std::array<std::string_view, 16> kNotATarget{"how", "what", "why", "when", "where", "who", "which", "if",
                                                       "about", "of", "with", "to", "me", "us", "that", "something"};

template <class Table>
const Alias* Find(const Table& table, std::string_view spoken) {
    const auto it = std::ranges::find(table, spoken, &Alias::spoken);
    return it == table.end() ? nullptr : &*it;
}

/// "github dot com" / "github.com" / "bbc.co.uk" -> domain, or nullopt.
std::optional<std::string> AsDomain(std::string target) {
    for (std::size_t p; (p = target.find(" dot ")) != std::string::npos;) target.replace(p, 5, ".");
    if (target.starts_with("www.")) target.erase(0, 4);
    if (target.size() > 253 || target.find('.') == std::string::npos) return std::nullopt;
    for (const auto& label : target | std::views::split('.')) {
        const std::string_view l{label.begin(), label.end()};
        if (l.empty() || l.size() > 63 || l.front() == '-' || l.back() == '-') return std::nullopt;
        if (!std::ranges::all_of(l, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-'; })) {
            return std::nullopt;
        }
    }
    const auto tld = target.substr(target.rfind('.') + 1);
    if (tld.size() < 2 || !std::ranges::all_of(tld, [](char c) { return std::isalpha(static_cast<unsigned char>(c)); })) {
        return std::nullopt;
    }
    return target;
}

std::optional<std::filesystem::path> FolderPath(std::string_view id) {
#if defined(_WIN32)
    const KNOWNFOLDERID* folder = nullptr;
    if (id == "documents") folder = &FOLDERID_Documents;
    else if (id == "downloads") folder = &FOLDERID_Downloads;
    else if (id == "desktop") folder = &FOLDERID_Desktop;
    else if (id == "pictures") folder = &FOLDERID_Pictures;
    else if (id == "music") folder = &FOLDERID_Music;
    else if (id == "videos") folder = &FOLDERID_Videos;
    else if (id == "home") folder = &FOLDERID_Profile;
    if (folder == nullptr) return std::nullopt;
    PWSTR raw = nullptr;
    // Honours OneDrive and other folder redirection.
    if (FAILED(SHGetKnownFolderPath(*folder, 0, nullptr, &raw))) {
        CoTaskMemFree(raw);
        return std::nullopt;
    }
    std::filesystem::path path{raw};
    CoTaskMemFree(raw);
    return path;
#else
    const auto home = GetEnv("HOME");
    if (!home) return std::nullopt;
    const std::filesystem::path h{*home};
    if (id == "home") return h;
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kSub{{
        {"documents", "Documents"}, {"downloads", "Downloads"}, {"desktop", "Desktop"},
        {"pictures", "Pictures"},   {"music", "Music"},         {"videos", "Videos"},
    }};
    for (auto [key, sub] : kSub) {
        if (key == id) return h / sub;
    }
    return std::nullopt;
#endif
}

/// Opens a path or URL with the desktop's default handler.
std::vector<std::string> OpenWithShell(std::string what) {
#if defined(_WIN32)
    return {"explorer.exe", std::move(what)};
#elif defined(__APPLE__)
    return {"open", std::move(what)};
#else
    return {"xdg-open", std::move(what)};
#endif
}

std::expected<std::vector<std::string>, std::string> AppCommand(std::string_view id) {
    if (id == "browser") return OpenWithShell("https://www.google.com");
#if defined(_WIN32)
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 11> kWin{{
        {"notepad", "notepad.exe"},     {"calculator", "calc.exe"},      {"paint", "mspaint.exe"},
        {"terminal", "wt.exe"},         {"cmd", "cmd.exe"},              {"powershell", "powershell.exe"},
        {"taskmanager", "taskmgr.exe"}, {"controlpanel", "control.exe"}, {"snipping", "SnippingTool.exe"},
        {"settings", ""},               {"clock", ""},
    }};
    if (id == "settings") return OpenWithShell("ms-settings:");
    if (id == "clock") return OpenWithShell("ms-clock:");
    for (auto [key, exe] : kWin) {
        if (key == id) return std::vector<std::string>{std::string{exe}};
    }
#elif defined(__APPLE__)
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kMac{{
        {"notepad", "TextEdit"},      {"calculator", "Calculator"},
        {"terminal", "Terminal"},     {"taskmanager", "Activity Monitor"},
        {"settings", "System Settings"}, {"clock", "Clock"},
    }};
    for (auto [key, app] : kMac) {
        if (key == id) return std::vector<std::string>{"open", "-a", std::string{app}};
    }
#else
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 5> kLinux{{
        {"notepad", "gnome-text-editor"},
        {"calculator", "gnome-calculator"},
        {"terminal", "x-terminal-emulator"},
        {"taskmanager", "gnome-system-monitor"},
        {"settings", "gnome-control-center"},
    }};
    for (auto [key, exe] : kLinux) {
        if (key == id) return std::vector<std::string>{std::string{exe}};
    }
#endif
    return std::unexpected("not available on this system");
}

}  // namespace

std::string UrlEncode(std::string_view text) {
    std::string out;
    for (char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (std::isalnum(c) || raw == '-' || raw == '_' || raw == '.' || raw == '~') out.push_back(raw);
        else if (raw == ' ') out.push_back('+');
        else out += std::format("%{:02X}", static_cast<unsigned>(c));
    }
    return out;
}

std::optional<Action> ActionRouter::Match(std::string_view utterance) const {
    std::string s = NormalizeRequest(utterance);

    // Web search: "search for X", "look up X", "google X".
    for (auto verb : kSearchVerbs) {
        std::string query = s;
        if (!StripPrefix(query, verb) || query.empty()) continue;
        if (verb == "google ") {  // "google maps" is a site, not a search
            if (const Alias* w = Find(kSites, "google " + query)) {
                return Action{.kind = Action::Kind::Website, .label = std::string{w->label}, .target = std::string{w->id}};
            }
        }
        StripSuffix(query, " on google");
        StripSuffix(query, " online");
        return Action{.kind = Action::Kind::Search,
                      .label = std::format("a web search for {}", query),
                      .target = "https://www.google.com/search?q=" + UrlEncode(query)};
    }

    bool isOpen = false;
    for (auto verb : kOpenVerbs) {
        if (StripPrefix(s, verb)) {
            isOpen = true;
            break;
        }
    }
    if (!isOpen || s.empty()) return std::nullopt;
    StripAllPrefixes(s, kArticles);
    for (auto suffix : {" app", " application", " program", " website", " site", " web site"}) StripSuffix(s, suffix);

    // Long requests ("start a story about a dragon who...") are questions, not commands.
    if (std::ranges::count(s, ' ') > 4) return std::nullopt;

    if (std::ranges::contains(kExplorer, std::string_view{s})) {
        return Action{.kind = Action::Kind::Explorer, .label = "File Explorer", .target = "home"};
    }
    std::string folder = s;
    StripSuffix(folder, " folder");
    StripSuffix(folder, " directory");
    if (const Alias* f = Find(kFolders, folder)) {
        return Action{.kind = Action::Kind::Folder, .label = std::string{f->label}, .target = std::string{f->id}};
    }
    if (const Alias* a = Find(kApps, s)) {
        return Action{.kind = Action::Kind::App, .label = std::string{a->label}, .target = std::string{a->id}};
    }
    if (const Alias* w = Find(kSites, s)) {
        return Action{.kind = Action::Kind::Website, .label = std::string{w->label}, .target = std::string{w->id}};
    }
    if (auto domain = AsDomain(s)) {
        return Action{.kind = Action::Kind::Website, .label = *domain, .target = "https://" + *domain};
    }
    // Only call it an unknown *thing to open* if it looks like a name.
    if (std::ranges::count(s, ' ') > 2 ||
        std::ranges::any_of(kNotATarget, [&](std::string_view w) { return HasWord(s, w); })) {
        return std::nullopt;
    }
    return Action{.kind = Action::Kind::Unknown, .label = s, .target = s};
}

std::expected<std::vector<std::string>, std::string> LaunchCommand(const Action& action) {
    switch (action.kind) {
        case Action::Kind::Explorer: {
#if defined(_WIN32)
            return std::vector<std::string>{"explorer.exe"};
#else
            auto home = FolderPath("home");
            if (!home) return std::unexpected("no home folder");
            return OpenWithShell(home->string());
#endif
        }
        case Action::Kind::Folder: {
            auto path = FolderPath(action.target);
            if (!path) return std::unexpected("unknown folder");
            return OpenWithShell(path->string());
        }
        case Action::Kind::App:
            return AppCommand(action.target);
        case Action::Kind::Website:
        case Action::Kind::Search:
            // Only https URLs built by the router get here.
            if (!action.target.starts_with("https://")) return std::unexpected("refusing non-https URL");
            return OpenWithShell(action.target);
        case Action::Kind::Unknown:
            break;
    }
    return std::unexpected("not something I can open");
}

std::string Perform(const Action& action) {
    if (action.kind == Action::Kind::Unknown) {
        return std::format("Sorry, I don't know how to open {}. I can open File Explorer, your folders, a few apps, "
                           "websites, or search the web.",
                           action.label);
    }
    auto argv = LaunchCommand(action);
    if (!argv) {
        spdlog::warn("action '{}': {}", action.label, argv.error());
        return std::format("Sorry, I can't open {} on this computer.", action.label);
    }
    const bool console = action.kind == Action::Kind::App && (action.target == "cmd" || action.target == "powershell");
    std::string line;
    for (const auto& a : *argv) line += (line.empty() ? "" : " ") + a;
    spdlog::debug("launching: {}", line);
    auto rc = RunProcess(*argv, {.stdinFile = std::nullopt, .quiet = true, .wait = false, .newConsole = console});
    if (!rc) {
        spdlog::warn("action '{}': {}", action.label, rc.error());
        return std::format("Sorry, I couldn't open {}.", action.label);
    }
    return std::format("Opening {}.", action.label);
}

std::string DescribeActions() {
    return "File Explorer; the Documents, Downloads, Desktop, Pictures, Music, Videos and home folders; Notepad, "
           "Calculator, Paint, Terminal, Command Prompt, PowerShell, Task Manager, Settings, Control Panel and the "
           "browser; websites such as YouTube, Gmail, GitHub or any spoken domain like 'example dot com'; and web "
           "searches ('search for ...').";
}

}  // namespace hc
