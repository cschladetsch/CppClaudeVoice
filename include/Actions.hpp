#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// Something the assistant can really do on this computer. Commands are
/// matched locally against a fixed allowlist before anything reaches the
/// LLM, and are launched without a shell: the only free-form text that can
/// end up on a command line is a URL-encoded search query or a validated
/// domain name.
struct Action {
    enum class Kind { Explorer, Folder, App, Website, Search, Unknown };
    Kind kind = Kind::Unknown;
    std::string label;              // spoken: "Opening <label>."
    std::string target;             // folder id, app id, URL or the unknown thing's name
};

/// Recognises "open/launch/start/show/go to ..." and "search for ..." requests.
class ActionRouter {
public:
    /// nullopt: not a command, let the LLM answer. Kind::Unknown: it is an
    /// "open X" command but X isn't something we can open.
    [[nodiscard]] std::optional<Action> Match(std::string_view utterance) const;
};

/// The argv that would launch an action on this platform (exposed for tests).
std::expected<std::vector<std::string>, std::string> LaunchCommand(const Action& action);

/// Launches it without waiting. Returns what to say.
std::string Perform(const Action& action);

/// Lists what the router understands, for the help text and the LLM prompt.
std::string DescribeActions();

std::string UrlEncode(std::string_view text);

}  // namespace hc
