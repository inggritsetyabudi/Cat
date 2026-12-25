#include "claw_driver/driver_internal.h"

#include <iostream>

#if defined(_WIN32)
#include "claw_driver/windows_argv.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {

// Execute the program `claw run` just built, without a shell:
// the binary path is handed to the operating system as one
// literal path, never interpolated into a command line a shell
// would parse. A folder named `evil"; touch PWNED; echo "` (or
// one holding spaces, quotes, `$(...)`, or backticks) therefore
// runs the built program instead of executing pieces of its own
// name. The child's stdin/stdout/stderr are claw's own, so the
// program's output reaches the terminal untouched.
//
// Exit status is forwarded exactly: a program returning 42
// makes `claw run` exit 42. A program killed by a signal makes
// claw die by the same signal (after restoring its default
// disposition and unblocking it), so a shell or test harness
// sees the same death it would have seen running the program
// directly; 128+signal is only the fallback if re-raising
// somehow returns. Spawn/wait failures of claw's own making
// are reported on stderr and exit 1.
int runBuiltProgram(const std::filesystem::path& program) {
    std::cout.flush();
    std::cerr.flush();
#if defined(_WIN32)
    const std::wstring executable = program.wstring();
    // CreateProcessW takes one command-line string; quote the
    // path for the child's CRT parser. No shell is involved.
    std::wstring commandLine = quoteWindowsCommandLineArgument(executable);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), commandLine.data(), nullptr,
                        nullptr, FALSE, 0, nullptr, nullptr, &startup,
                        &process)) {
        std::cerr << "claw run: cannot execute " << program.string()
                  << " (CreateProcess failed, error " << GetLastError()
                  << ")\n";
        return 1;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(exitCode);
#else
    std::string path = program.string();
    char* argv[] = {path.data(), nullptr};
    pid_t pid = 0;
    const int spawnError =
        posix_spawn(&pid, path.c_str(), nullptr, nullptr, argv, environ);
    if (spawnError != 0) {
        std::cerr << "claw run: cannot execute " << path << ": "
                  << std::strerror(spawnError) << "\n";
        return 1;
    }
    int status = 0;
    pid_t waited = 0;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0) {
        std::cerr << "claw run: cannot wait for " << path << ": "
                  << std::strerror(errno) << "\n";
        return 1;
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        const int signalNumber = WTERMSIG(status);
        struct sigaction action {};
        action.sa_handler = SIG_DFL;
        sigemptyset(&action.sa_mask);
        sigaction(signalNumber, &action, nullptr);
        sigset_t unblock;
        sigemptyset(&unblock);
        sigaddset(&unblock, signalNumber);
        sigprocmask(SIG_UNBLOCK, &unblock, nullptr);
        std::raise(signalNumber);
        std::_Exit(128 + signalNumber);
    }
    std::cerr << "claw run: " << path
              << " ended without an exit status or a signal\n";
    return 1;
#endif
}

} // namespace driver_detail

} // namespace claw::driver
