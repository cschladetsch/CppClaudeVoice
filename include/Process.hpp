#pragma once

#include <chrono>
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
    /// Send stdout and stderr to this file (created or truncated) instead;
    /// overrides quiet. For tools whose output explains a failure.
    std::optional<std::filesystem::path> outputFile = std::nullopt;
};

/// Runs argv[0] (searched on PATH) without a shell. With wait (the default)
/// it blocks and returns the exit code; otherwise the child is reaped in the
/// background and 0 is returned once it has started.
std::expected<int, std::string> RunProcess(std::span<const std::string> argv,
                                           const ProcessOptions& options = {});

struct ProcessOutput {
    int exitCode = 0;
    std::string out;  // stdout; stderr is discarded
};
/// Runs argv[0] without a shell, no console window, and collects its
/// stdout. A child still running after `timeout` is killed (an error).
std::expected<ProcessOutput, std::string> RunProcessOutput(std::span<const std::string> argv,
                                                           std::chrono::milliseconds timeout = std::chrono::seconds{20});

/// Quotes one argument per the CommandLineToArgvW rules (exposed for tests).
std::string QuoteWindowsArg(std::string_view arg);

}  // namespace hc
