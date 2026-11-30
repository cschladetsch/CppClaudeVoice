#include "Process.hpp"

#include <cerrno>
#include <cstring>
#include <format>
#include <algorithm>
#include <memory>

#if defined(_WIN32)
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <unistd.h>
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
    if (options.outputFile) {
        nul.reset(CreateFileW(options.outputFile->wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
        if (nul.get() == INVALID_HANDLE_VALUE) {
            nul.release();
            return std::unexpected(std::format("cannot write {}", options.outputFile->string()));
        }
    } else if (options.quiet) {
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


std::expected<ProcessOutput, std::string> RunProcessOutput(std::span<const std::string> argv,
                                                           std::chrono::milliseconds timeout) {
    if (argv.empty()) return std::unexpected("RunProcessOutput: empty argv");
    std::string cmd;
    for (const auto& a : argv) {
        if (!cmd.empty()) cmd.push_back(' ');
        cmd += QuoteWindowsArg(a);
    }
    std::wstring wcmd = Widen(cmd);

    SECURITY_ATTRIBUTES sa{.nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    HANDLE readRaw = nullptr, writeRaw = nullptr;
    if (!CreatePipe(&readRaw, &writeRaw, &sa, 0)) return std::unexpected("CreatePipe failed");
    UniqueHandle readEnd{readRaw}, writeEnd{writeRaw};
    SetHandleInformation(readRaw, HANDLE_FLAG_INHERIT, 0);
    UniqueHandle nul{CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                 OPEN_EXISTING, 0, nullptr)};

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul.get();
    si.hStdOutput = writeRaw;
    si.hStdError = nul.get();
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return std::unexpected(std::format("cannot start '{}' (error {})", argv[0], GetLastError()));
    }
    UniqueHandle process{pi.hProcess}, thread{pi.hThread};
    writeEnd.reset();  // so ReadFile sees EOF when the child exits

    ProcessOutput result;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    char buffer[4096];
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(readRaw, nullptr, 0, nullptr, &avail, nullptr)) break;  // closed: child is done
        if (avail > 0) {
            DWORD got = 0;
            if (!ReadFile(readRaw, buffer, std::min(avail, static_cast<DWORD>(sizeof buffer)), &got, nullptr) || got == 0) break;
            result.out.append(buffer, got);
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
            // Drain whatever is left, then stop.
            while (PeekNamedPipe(readRaw, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD got = 0;
                if (!ReadFile(readRaw, buffer, std::min(avail, static_cast<DWORD>(sizeof buffer)), &got, nullptr) || got == 0) break;
                result.out.append(buffer, got);
            }
            break;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            TerminateProcess(pi.hProcess, 1);
            return std::unexpected(std::format("'{}' took longer than {} ms", argv[0], timeout.count()));
        }
        Sleep(15);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    result.exitCode = static_cast<int>(code);
    return result;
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
    const std::string outputPath = options.outputFile ? options.outputFile->string() : std::string{};
    if (options.outputFile) {
        posix_spawn_file_actions_addopen(&actions, 1, outputPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&actions, 1, 2);
    } else if (options.quiet) {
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

std::expected<ProcessOutput, std::string> RunProcessOutput(std::span<const std::string> argv,
                                                           std::chrono::milliseconds timeout) {
    if (argv.empty()) return std::unexpected("RunProcessOutput: empty argv");
    std::vector<char*> cargv;
    for (const auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
    cargv.push_back(nullptr);

    int fds[2];
    if (pipe(fds) != 0) return std::unexpected(std::format("pipe: {}", std::strerror(errno)));
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, fds[1], 1);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    pid_t pid = 0;
    const int rc = posix_spawnp(&pid, cargv[0], &actions, nullptr, cargv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (rc != 0) {
        close(fds[0]);
        return std::unexpected(std::format("cannot start '{}': {}", argv[0], std::strerror(rc)));
    }

    ProcessOutput result;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    bool timedOut = false;
    char buffer[4096];
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            timedOut = true;
            break;
        }
        pollfd p{.fd = fds[0], .events = POLLIN, .revents = 0};
        const int ready = poll(&p, 1, static_cast<int>(left.count()));
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            timedOut = ready == 0;
            break;
        }
        const ssize_t got = read(fds[0], buffer, sizeof buffer);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        result.out.append(buffer, static_cast<std::size_t>(got));
    }
    close(fds[0]);
    if (timedOut) kill(pid, SIGKILL);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (timedOut) return std::unexpected(std::format("'{}' took longer than {} ms", argv[0], timeout.count()));
    result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return result;
}

#endif


}  // namespace hc
