#include "Process.hpp"

#include <cerrno>
#include <cstring>
#include <format>
#include <memory>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <vector>
extern char** environ;
#endif

namespace hc {

std::string QuoteWindowsArg(std::string_view arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string_view::npos) return std::string{arg};
    std::string out = "\"";
    std::size_t backslashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        if (c == '"') {
            out.append(backslashes * 2 + 1, '\\');
        } else {
            out.append(backslashes, '\\');
        }
        backslashes = 0;
        out.push_back(c);
    }
    out.append(backslashes * 2, '\\');
    out.push_back('"');
    return out;
}

#if defined(_WIN32)

namespace {

std::wstring Widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

struct HandleCloser {
    void operator()(HANDLE h) const noexcept {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

}  // namespace

std::expected<int, std::string> RunProcess(std::span<const std::string> argv, const ProcessOptions& options) {
    if (argv.empty()) return std::unexpected("RunProcess: empty argv");

    std::string cmd;
    for (const auto& a : argv) {
        if (!cmd.empty()) cmd.push_back(' ');
        cmd += QuoteWindowsArg(a);
    }
    std::wstring wcmd = Widen(cmd);

    SECURITY_ATTRIBUTES sa{.nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    UniqueHandle in, nul;
    if (options.stdinFile) {
        in.reset(CreateFileW(options.stdinFile->wstring().c_str(), GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr));
        if (in.get() == INVALID_HANDLE_VALUE) {
            in.release();
            return std::unexpected(std::format("cannot open {}", options.stdinFile->string()));
        }
    }
    if (options.quiet) {
        nul.reset(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    const bool redirect = !options.newConsole;
    if (redirect) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in ? in.get() : GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = nul ? nul.get() : GetStdHandle(STD_OUTPUT_HANDLE);
        si.hStdError = nul ? nul.get() : GetStdHandle(STD_ERROR_HANDLE);
    }
    const DWORD flags = options.newConsole ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW;

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, redirect ? TRUE : FALSE, flags, nullptr, nullptr, &si,
                        &pi)) {
        return std::unexpected(std::format("cannot start '{}' (error {})", argv[0], GetLastError()));
    }
    UniqueHandle process{pi.hProcess}, thread{pi.hThread};
    if (!options.wait) return 0;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    return static_cast<int>(code);
}

#else

std::expected<int, std::string> RunProcess(std::span<const std::string> argv, const ProcessOptions& options) {
    if (argv.empty()) return std::unexpected("RunProcess: empty argv");

    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
    cargv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    const std::string stdinPath = options.stdinFile ? options.stdinFile->string() : std::string{};
    if (options.stdinFile) posix_spawn_file_actions_addopen(&actions, 0, stdinPath.c_str(), O_RDONLY, 0);
    if (options.quiet) {
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    }

    pid_t pid = 0;
    const int rc = posix_spawnp(&pid, cargv[0], &actions, nullptr, cargv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) return std::unexpected(std::format("cannot start '{}': {}", argv[0], std::strerror(rc)));

    if (!options.wait) {
        // Reap it whenever it exits so it never lingers as a zombie.
        std::thread([pid] {
            int ignored = 0;
            while (waitpid(pid, &ignored, 0) < 0 && errno == EINTR) {
            }
        }).detach();
        return 0;
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return std::unexpected(std::format("waitpid: {}", std::strerror(errno)));
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return std::unexpected(std::format("'{}' terminated by signal {}", argv[0], WTERMSIG(status)));
}

#endif

}  // namespace hc
