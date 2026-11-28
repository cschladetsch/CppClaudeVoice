#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace hc {

struct ProcessOptions {
    std::optional<std::filesystem::path> stdinFile;  // redirect stdin from this file
    bool quiet = true;                                // discard stdout/stderr
    bool wait = true;                                 // false: launch and return 0 at once
    bool newConsole = false;                          // Windows: give console apps their own window
};

/// Runs argv[0] (searched on PATH) without a shell. With wait (the default)
/// it blocks and returns the exit code; otherwise the child is reaped in the
/// background and 0 is returned once it has started.
std::expected<int, std::string> RunProcess(std::span<const std::string> argv,
                                           const ProcessOptions& options = {});

/// Quotes one argument per the CommandLineToArgvW rules (exposed for tests).
std::string QuoteWindowsArg(std::string_view arg);

}  // namespace hc
