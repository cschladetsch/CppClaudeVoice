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
};

/// Runs argv[0] (searched on PATH) without a shell and waits for it.
/// Returns the exit code.
std::expected<int, std::string> RunProcess(std::span<const std::string> argv,
                                           const ProcessOptions& options = {});

/// Quotes one argument per the CommandLineToArgvW rules (exposed for tests).
std::string QuoteWindowsArg(std::string_view arg);

}  // namespace hc
