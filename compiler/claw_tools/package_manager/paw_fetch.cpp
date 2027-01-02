#include "claw_tools/package_manager/paw_fetch.h"

#include "claw_tools/package_manager/paw_manifest.h"
#include "claw_tools/package_manager/paw_sha256.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

// Canonical package tree checksum (defined here, documented
// in docs/getting_started/PACKAGES.md): SHA-256 over every
// regular file in the package tree except the top-level .git,
// in byte-sorted relative-path order (POSIX '/' separators),
// each file framed as
//   <relative path> NUL <decimal byte size> NUL <contents> NUL
// The framing makes path/content boundaries unambiguous, so
// no two different trees share a byte stream. File modes are
// not part of the checksum: cache files are read-only, and a
// package has no build scripts or prebuilt binaries to run.
//
// Extraction rules, enforced before anything is cached:
// symlinks and non-regular files are rejected (a package is
// plain source), prebuilt binary extensions are rejected,
// .gitmodules is rejected (submodules are staged, not
// silently half-fetched), and file count / size are bounded.

namespace paw {

namespace {

constexpr size_t kMaxFiles = 10000;
constexpr uint64_t kMaxFileBytes = 64ull * 1024 * 1024;
constexpr uint64_t kMaxTotalBytes = 256ull * 1024 * 1024;

// A path as UTF-8 text on every OS. path::string() is the
// ANSI codepage on Windows, so diagnostics, map keys and
// the scratch path handed to git would mangle a non-ASCII
// package or cache folder; the u8string form is exact.
std::string pathText(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

std::filesystem::path pathFromUtf8(const std::string& text) {
    return std::filesystem::path(
        std::u8string(text.begin(), text.end()));
}

std::optional<std::filesystem::path> envPath(const char* name) {
#if defined(_WIN32)
    // The wide environment is the exact text: getenv decodes
    // through the ANSI codepage, so a PAW_HOME (or a
    // USERPROFILE) outside that codepage named a folder that
    // does not exist. Claw reads the same wide form, so both
    // tools name one home.
    const std::wstring wideName(name, name + std::strlen(name));
    const wchar_t* wideValue = _wgetenv(wideName.c_str());
    if (wideValue == nullptr || *wideValue == L'\0') {
        return std::nullopt;
    }
    std::wstring text(wideValue);
    // Same rule as claw: a quoted "~/..." is not expanded by
    // the shell, so expand the one leading form here --
    // otherwise Paw fills a literal "~" folder while claw
    // reads the real home and finds an empty cache.
    if (text == L"~" || text.rfind(L"~/", 0) == 0 ||
        text.rfind(L"~\\", 0) == 0) {
        const wchar_t* home = _wgetenv(L"HOME");
        if (home == nullptr || *home == L'\0') {
            home = _wgetenv(L"USERPROFILE");
        }
        if (home != nullptr && *home != L'\0') {
            text = std::wstring(home) + text.substr(1);
        }
    }
    return std::filesystem::path(text);
#else
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') return std::nullopt;
    std::string text(value);
    if (text == "~" || text.rfind("~/", 0) == 0 ||
        text.rfind("~\\", 0) == 0) {
        const char* home = std::getenv("HOME");
        if (home == nullptr || *home == '\0') {
            home = std::getenv("USERPROFILE");
        }
        if (home != nullptr && *home != '\0') {
            text = std::string(home) + text.substr(1);
        }
    }
    return pathFromUtf8(text);
#endif
}

// Names scratch/staged folders per process: a constant 0
// on Windows made two concurrent fetches of one package
// share (and delete) each other's staging tree.
long long processId() {
#ifdef _WIN32
    return static_cast<long long>(::GetCurrentProcessId());
#else
    return static_cast<long long>(getpid());
#endif
}

std::string readFileBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw PawError("cannot read '" + pathText(path) + "'.");
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

void writeFileBytes(const std::filesystem::path& path,
                    const std::string& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw PawError("cannot write '" + pathText(path) + "'.");
    }
    output << bytes;
    output.flush();
    if (!output) {
        throw PawError("cannot write '" + pathText(path) + "'.");
    }
}

// Run git with an argv vector (never a shell: URLs and tags
// from claw.toml are data, not command text). Captures stdout
// and stderr; returns the exit status.
struct GitResult {
    int status = -1;
    std::string out;
    std::string err;
};

#ifdef _WIN32
// One argument for the child's CRT parser, not for a shell:
// always quoted, backslashes doubled only where they would
// consume a quote (the CommandLineToArgvW rule).
std::wstring quoteWindowsArg(const std::wstring& argument) {
    std::wstring quoted(1, L'"');
    size_t backslashes = 0;
    for (const wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        if (character == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
        } else {
            quoted.append(backslashes, L'\\');
        }
        backslashes = 0;
        quoted.push_back(character);
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int length = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
        static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        throw PawError(
            "a git argument is not valid UTF-8 text; package "
            "paths and git URLs are UTF-8 on every OS.");
    }
    std::wstring wide(static_cast<size_t>(length), L'\0');
    ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                          text.data(),
                          static_cast<int>(text.size()),
                          wide.data(), length);
    return wide;
}

// The system git, found on PATH only: CreateProcess with a
// bare name also searches the current folder, where a
// cloned project could plant a git.exe Paw would run.
// Relative PATH entries are skipped for the same reason.
std::optional<std::filesystem::path> findGitOnPath() {
    const wchar_t* pathEnv = _wgetenv(L"PATH");
    if (pathEnv == nullptr) return std::nullopt;
    const std::wstring entries(pathEnv);
    size_t start = 0;
    while (start <= entries.size()) {
        const size_t semi = entries.find(L';', start);
        std::wstring entry = entries.substr(
            start, semi == std::wstring::npos
                       ? std::wstring::npos
                       : semi - start);
        start = semi == std::wstring::npos ? entries.size() + 1
                                           : semi + 1;
        if (entry.size() >= 2 && entry.front() == L'"' &&
            entry.back() == L'"') {
            entry = entry.substr(1, entry.size() - 2);
        }
        if (entry.empty()) continue;
        const std::filesystem::path dir(entry);
        if (!dir.is_absolute()) continue;
        const std::filesystem::path candidate = dir / "git.exe";
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return std::nullopt;
}
#endif

GitResult runGit(const std::vector<std::string>& args) {
#ifdef _WIN32
    // The Windows form of the POSIX runner below: argv only,
    // never a shell, stdout/stderr captured through pipes,
    // stdin from NUL, and credentials never prompted for.
    const auto git = findGitOnPath();
    if (!git.has_value()) {
        GitResult missing;
        missing.status = 127;
        return missing;
    }
    std::wstring commandLine = quoteWindowsArg(git->wstring());
    for (size_t i = 1; i < args.size(); ++i) {
        commandLine += L' ';
        commandLine += quoteWindowsArg(utf8ToWide(args[i]));
    }
    // Inherit the environment with GIT_TERMINAL_PROMPT=0
    // forced, exactly as the POSIX child sets it.
    std::vector<std::wstring> envEntries;
    if (wchar_t* inherited = ::GetEnvironmentStringsW()) {
        for (const wchar_t* entry = inherited; *entry != L'\0';) {
            const std::wstring text(entry);
            entry += text.size() + 1;
            const size_t equal = text.find(L'=');
            const std::wstring key = text.substr(0, equal);
            if (_wcsicmp(key.c_str(), L"GIT_TERMINAL_PROMPT") ==
                0) {
                continue;
            }
            envEntries.push_back(text);
        }
        ::FreeEnvironmentStringsW(inherited);
    }
    envEntries.push_back(L"GIT_TERMINAL_PROMPT=0");
    // CreateProcess expects the block sorted by name; the
    // forced entry takes its sorted place, not the end.
    std::sort(envEntries.begin(), envEntries.end(),
              [](const std::wstring& a, const std::wstring& b) {
                  return _wcsicmp(a.c_str(), b.c_str()) < 0;
              });
    std::vector<wchar_t> envBlock;
    for (const auto& entry : envEntries) {
        envBlock.insert(envBlock.end(), entry.begin(),
                        entry.end());
        envBlock.push_back(L'\0');
    }
    envBlock.push_back(L'\0');

    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES),
                                nullptr, TRUE};
    HANDLE outRead = nullptr;
    HANDLE outWrite = nullptr;
    HANDLE errRead = nullptr;
    HANDLE errWrite = nullptr;
    if (!::CreatePipe(&outRead, &outWrite, &inherit, 0) ||
        !::CreatePipe(&errRead, &errWrite, &inherit, 0)) {
        throw PawError("cannot create pipes to run git.");
    }
    ::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);
    HANDLE nullIn = ::CreateFileW(
        L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &inherit, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nullIn;
    startup.hStdOutput = outWrite;
    startup.hStdError = errWrite;
    PROCESS_INFORMATION process{};
    const BOOL created = ::CreateProcessW(
        git->wstring().c_str(), commandLine.data(), nullptr,
        nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
        envBlock.data(),
        nullptr, &startup, &process);
    const DWORD createError = ::GetLastError();
    ::CloseHandle(outWrite);
    ::CloseHandle(errWrite);
    if (nullIn != nullptr && nullIn != INVALID_HANDLE_VALUE) {
        ::CloseHandle(nullIn);
    }
    if (!created) {
        ::CloseHandle(outRead);
        ::CloseHandle(errRead);
        if (createError == ERROR_FILE_NOT_FOUND ||
            createError == ERROR_PATH_NOT_FOUND) {
            GitResult missing;
            missing.status = 127;
            return missing;
        }
        throw PawError("cannot run `git` (Windows error " +
                       std::to_string(createError) + ").");
    }
    // Drain both pipes before waiting so a chatty git cannot
    // deadlock on a full pipe buffer.
    GitResult result;
    const auto drain = [](HANDLE pipe, std::string* sink) {
        std::array<char, 8192> chunk{};
        DWORD readBytes = 0;
        while (::ReadFile(pipe, chunk.data(),
                          static_cast<DWORD>(chunk.size()),
                          &readBytes, nullptr) &&
               readBytes > 0) {
            sink->append(chunk.data(), readBytes);
        }
        ::CloseHandle(pipe);
    };
    std::thread outThread(drain, outRead, &result.out);
    std::thread errThread(drain, errRead, &result.err);
    outThread.join();
    errThread.join();
    ::WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 0;
    if (::GetExitCodeProcess(process.hProcess, &exitCode)) {
        result.status = static_cast<int>(exitCode);
    }
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return result;
#else
    int outPipe[2];
    int errPipe[2];
    if (pipe(outPipe) != 0 || pipe(errPipe) != 0) {
        throw PawError("cannot create pipes to run git: " +
                       std::string(std::strerror(errno)) + ".");
    }
    const pid_t pid = fork();
    if (pid < 0) {
        throw PawError("cannot fork to run git: " +
                       std::string(std::strerror(errno)) + ".");
    }
    if (pid == 0) {
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(errPipe[1], STDERR_FILENO);
        close(outPipe[0]);
        close(outPipe[1]);
        close(errPipe[0]);
        close(errPipe[1]);
        // Never prompt for credentials on a terminal Paw does
        // not own; a private repository fails by name instead
        // of hanging.
        setenv("GIT_TERMINAL_PROMPT", "0", 1);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& arg : args) {
            argv.push_back(const_cast<char*>(arg.c_str()));
        }
        argv.push_back(nullptr);
        execvp(argv.front(), argv.data());
        _exit(127);
    }
    close(outPipe[1]);
    close(errPipe[1]);
    GitResult result;
    // Drain both pipes before waiting so a chatty git cannot
    // deadlock on a full pipe buffer.
    std::array<struct pollfd, 2> fds{};
    fds[0].fd = outPipe[0];
    fds[0].events = POLLIN;
    fds[1].fd = errPipe[0];
    fds[1].events = POLLIN;
    int open = 2;
    while (open > 0) {
        if (poll(fds.data(), fds.size(), -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        for (size_t i = 0; i < fds.size(); ++i) {
            if (fds[i].fd < 0) continue;
            if ((fds[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
                continue;
            }
            std::array<char, 8192> chunk{};
            const ssize_t readBytes =
                read(fds[i].fd, chunk.data(), chunk.size());
            if (readBytes > 0) {
                (i == 0 ? result.out : result.err)
                    .append(chunk.data(),
                            static_cast<size_t>(readBytes));
            } else {
                close(fds[i].fd);
                fds[i].fd = -1;
                --open;
            }
        }
    }
    int waitStatus = 0;
    while (waitpid(pid, &waitStatus, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(waitStatus)) {
        result.status = WEXITSTATUS(waitStatus);
    }
    return result;
#endif
}

std::string trimCopy(const std::string& text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

GitResult gitOrFail(const std::vector<std::string>& args,
                    const std::string& what) {
    GitResult result = runGit(args);
    if (result.status == 127) {
        throw PawError(
            "cannot run `git` while " + what +
            ": git was not found on PATH. Hint: install git; "
            "Paw fetches git dependencies with the system git.");
    }
    if (result.status != 0) {
        std::string detail = trimCopy(result.err);
        if (detail.empty()) detail = trimCopy(result.out);
        throw PawError("git failed while " + what + " (exit " +
                       std::to_string(result.status) + ")" +
                       (detail.empty() ? std::string(".")
                                       : ": " + detail));
    }
    return result;
}

// One file of a package tree, relative path in POSIX form.
struct TreeFile {
    std::string relative;
    std::filesystem::path absolute;
    uint64_t size = 0;
};

bool hasPrebuiltExtension(const std::string& relative) {
    const size_t slash = relative.rfind('/');
    const std::string base = slash == std::string::npos
                                 ? relative
                                 : relative.substr(slash + 1);
    const size_t dot = base.rfind('.');
    if (dot == std::string::npos || dot == 0) return false;
    std::string extension = base.substr(dot);
    for (char& ch : extension) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 32);
    }
    return extension == ".o" || extension == ".obj" ||
           extension == ".so" || extension == ".a" ||
           extension == ".lib" || extension == ".dll" ||
           extension == ".dylib" || extension == ".exe";
}

// Scan a package tree under the extraction rules above and
// return its files in canonical (byte-sorted path) order.
// `origin` names the package in diagnostics. A clone scratch
// tree carries a top-level .git that is not package content;
// a cache (or staged cache) tree must not: the checksum
// excludes .git, so a planted one would ride along unhashed
// inside the immutable folder. Cache trees also hold no
// empty directories -- Paw installs files only, so an empty
// folder is tampering, not package content.
std::vector<TreeFile> scanTree(const std::filesystem::path& root,
                               const std::string& origin,
                               bool cacheTree = false) {
    std::vector<TreeFile> files;
    std::vector<std::string> directories;
    uint64_t totalBytes = 0;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(
        root, std::filesystem::directory_options::none, ec);
    if (ec) {
        throw PawError("cannot read package tree at '" +
                       pathText(root) + "' (" + origin + ").");
    }
    for (const auto& entry : it) {
        const std::filesystem::path relativePath =
            std::filesystem::relative(entry.path(), root, ec);
        if (ec) {
            throw PawError("cannot read package tree at '" +
                           pathText(root) + "' (" + origin + ").");
        }
        const std::u8string relativeUtf8 =
            relativePath.generic_u8string();
        const std::string relative(relativeUtf8.begin(),
                                   relativeUtf8.end());
        if (relative == ".git" ||
            relative.rfind(".git/", 0) == 0) {
            if (cacheTree) {
                throw PawError(
                    "cached package " + origin + " contains '" +
                    relative +
                    "'; Paw never caches a .git, and the tree "
                    "checksum excludes it, so it cannot ride "
                    "along inside the immutable cache. Hint: "
                    "delete that cache folder and run "
                    "`paw fetch` again to restore it.");
            }
            if (entry.is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        for (const char ch : relative) {
            const auto byte = static_cast<unsigned char>(ch);
            if (byte < 0x20 || byte == 0x7F || ch == '\\' ||
                ch == '"') {
                throw PawError(
                    "package " + origin + " contains path '" +
                    relative +
                    "' with a control, backslash or quote "
                    "character; package paths are plain POSIX "
                    "relative paths. Hint: rename that file in "
                    "the package.");
            }
        }
        if (relative == ".gitmodules") {
            throw PawError(
                "package " + origin +
                    " declares git submodules (.gitmodules), "
                    "which `paw fetch` does not fetch yet "
                    "(staged). Hint: vendor the submodule "
                    "contents as plain files, or declare it as "
                    "its own git dependency.");
        }
        if (entry.is_symlink(ec)) {
            throw PawError(
                "package " + origin + " contains symlink '" +
                relative +
                "'; a cached package is plain source and a "
                "symlink could point outside it. Hint: replace "
                "the symlink with the file it points at.");
        }
        if (entry.is_directory(ec)) {
            directories.push_back(relative);
            continue;
        }
        if (!entry.is_regular_file(ec)) {
            throw PawError("package " + origin +
                           " contains non-regular file '" +
                           relative +
                           "'; a cached package is plain source "
                           "files only.");
        }
        if (hasPrebuiltExtension(relative)) {
            throw PawError(
                "package " + origin + " contains prebuilt binary '" +
                relative +
                "'; packages ship source only, never prebuilt "
                "binaries (ratified). Hint: remove it from the "
                "package; native libraries are named in [link] "
                "libraries and resolved from the system.");
        }
        const uint64_t size = entry.file_size(ec);
        if (ec) {
            throw PawError("cannot stat '" + pathText(entry.path()) +
                           "'.");
        }
        if (size > kMaxFileBytes) {
            throw PawError(
                "package " + origin + " file '" + relative +
                "' is " + std::to_string(size) +
                " bytes, over the 64 MiB per-file fetch bound. "
                "Hint: packages are source; large assets do "
                "not belong in one.");
        }
        totalBytes += size;
        if (totalBytes > kMaxTotalBytes) {
            throw PawError("package " + origin +
                           " is over the 256 MiB total fetch "
                           "bound. Hint: packages are source; "
                           "large assets do not belong in one.");
        }
        files.push_back(TreeFile{relative, entry.path(), size});
        if (files.size() > kMaxFiles) {
            throw PawError("package " + origin + " has over " +
                           std::to_string(kMaxFiles) +
                           " files, over the fetch bound.");
        }
    }
    std::sort(files.begin(), files.end(),
              [](const TreeFile& a, const TreeFile& b) {
                  return a.relative < b.relative;
              });
    if (cacheTree) {
        for (const auto& directory : directories) {
            const std::string prefix = directory + "/";
            const bool holdsFile = std::any_of(
                files.begin(), files.end(),
                [&](const TreeFile& file) {
                    return file.relative.rfind(prefix, 0) == 0;
                });
            if (!holdsFile) {
                throw PawError(
                    "cached package " + origin +
                    " contains empty folder '" + directory +
                    "'; Paw installs package files only, so "
                    "the immutable cache was modified. Hint: "
                    "delete that cache folder and run "
                    "`paw fetch` again to restore it.");
            }
        }
    }
    return files;
}

std::string treeChecksum(const std::vector<TreeFile>& files) {
    Sha256 hash;
    const char nul = '\0';
    for (const auto& file : files) {
        hash.update(file.relative);
        hash.update(&nul, 1);
        hash.update(std::to_string(file.size));
        hash.update(&nul, 1);
        std::ifstream input(file.absolute, std::ios::binary);
        if (!input) {
            throw PawError("cannot read '" + pathText(file.absolute) +
                           "'.");
        }
        std::array<char, 65536> chunk{};
        uint64_t readTotal = 0;
        while (input) {
            input.read(chunk.data(),
                       static_cast<std::streamsize>(chunk.size()));
            const std::streamsize got = input.gcount();
            if (got > 0) {
                hash.update(chunk.data(), static_cast<size_t>(got));
                readTotal += static_cast<uint64_t>(got);
            }
        }
        if (readTotal != file.size) {
            throw PawError("file '" + pathText(file.absolute) +
                           "' changed size while hashing; the "
                           "package tree must be stable during "
                           "fetch.");
        }
        hash.update(&nul, 1);
    }
    return hash.hexDigest();
}

void makeReadOnly(const std::filesystem::path& root) {
    std::error_code ec;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(root, ec)) {
        std::filesystem::permissions(
            entry.path(),
            entry.is_directory(ec)
                ? std::filesystem::perms::owner_read |
                      std::filesystem::perms::owner_exec |
                      std::filesystem::perms::group_read |
                      std::filesystem::perms::group_exec |
                      std::filesystem::perms::others_read |
                      std::filesystem::perms::others_exec
                : std::filesystem::perms::owner_read |
                      std::filesystem::perms::group_read |
                      std::filesystem::perms::others_read,
            std::filesystem::perm_options::replace, ec);
    }
    std::filesystem::permissions(
        root,
        std::filesystem::perms::owner_read |
            std::filesystem::perms::owner_exec |
            std::filesystem::perms::group_read |
            std::filesystem::perms::group_exec |
            std::filesystem::perms::others_read |
            std::filesystem::perms::others_exec,
        std::filesystem::perm_options::replace, ec);
}

// Remove a tree Paw created (clone scratch, staged cache
// copy). Cache copies are read-only, so restore write bits
// first; failure to clean scratch is not a fetch failure.
void removeTreeQuietly(const std::filesystem::path& root) {
    std::error_code ec;
    // A pre-planted symlink at a scratch/staged path is
    // unlinked itself, never walked: following it would
    // chmod (and try to delete) whatever tree it points at.
    if (std::filesystem::is_symlink(root, ec)) {
        std::filesystem::remove(root, ec);
        return;
    }
    if (!std::filesystem::exists(root, ec)) return;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(root, ec)) {
        std::filesystem::permissions(
            entry.path(), std::filesystem::perms::owner_all,
            std::filesystem::perm_options::add, ec);
    }
    std::filesystem::permissions(root,
                                 std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::add,
                                 ec);
    std::filesystem::remove_all(root, ec);
}

struct LockedPackage {
    std::string name;
    std::string version;
    std::string source;  // git+<url>#<rev>
    std::string sha256;
    // The tag this resolution was declared with, when the
    // first declaration was tag-pinned: a second declaration
    // with a different tag could resolve to a different
    // revision, so it is a conflict, never silently merged.
    std::string declaredTag;
    std::set<std::string> dependencies;  // "name version" edges
};

// An existing paw.lock, parsed with the same strict format
// rules claw enforces (sorted entries, exact keys, closed
// DAG graph). Fetch needs its checksums for the immutability
// check (same name+version must keep its checksum), so a
// malformed prior lock is a named error, never leniently
// half-read: deleting a sha256 line must not turn a moved
// tag into a silent re-pin. Re-pinning explicitly is
// deleting paw.lock whole, as the diagnostics tutor.
struct PriorLockEntry {
    std::string version;
    std::string source;
    std::string sha256;
    std::vector<std::string> dependencies;
};

bool isLowerHexOf(const std::string& text, size_t length) {
    if (text.size() != length) return false;
    for (const char ch : text) {
        const bool ok = (ch >= '0' && ch <= '9') ||
                        (ch >= 'a' && ch <= 'f');
        if (!ok) return false;
    }
    return true;
}

bool isPriorLockSource(const std::string& source) {
    if (source == "registry") return true;
    if (source.rfind("git+", 0) != 0) return false;
    const size_t hash = source.rfind('#');
    if (hash == std::string::npos || hash <= 4) return false;
    if (!isLowerHexOf(source.substr(hash + 1), 40)) return false;
    const std::string url = source.substr(4, hash - 4);
    if (url.empty() || url.front() == '-') return false;
    for (const char ch : url) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte <= 0x20 || byte == 0x7F || ch == '"' ||
            ch == '\'' || ch == '\\' || ch == '#') {
            return false;
        }
    }
    const size_t schemeEnd = url.find("://");
    if (schemeEnd != std::string::npos) {
        const std::string scheme = url.substr(0, schemeEnd);
        if (scheme != "https" && scheme != "http" &&
            scheme != "git" && scheme != "ssh" &&
            scheme != "file") {
            return false;
        }
        const size_t authority = schemeEnd + 3;
        return authority < url.size() && url[authority] != '-';
    }
    return url.find("::") == std::string::npos;
}

std::map<std::string, PriorLockEntry> readPriorLock(
    const std::filesystem::path& lockPath) {
    std::map<std::string, PriorLockEntry> entries;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(lockPath, ec)) {
        if (std::filesystem::exists(
                std::filesystem::symlink_status(lockPath, ec))) {
            throw PawError(
                "existing paw.lock at '" + pathText(lockPath) +
                "' is not a regular file. Hint: remove that "
                "entry and run `paw fetch` to regenerate "
                "paw.lock.");
        }
        return entries;
    }
    const std::string text = readFileBytes(lockPath);
    const auto fail = [&lockPath](size_t line,
                                  const std::string& message) {
        throw PawError(
            "existing paw.lock at '" + pathText(lockPath) +
            "' is invalid (line " + std::to_string(line) +
            "): " + message +
            " Hint: paw.lock is written by Paw and its "
            "checksums are what make a moved tag a named "
            "conflict, so fetch never half-reads a malformed "
            "lock. Restore paw.lock from version control, or "
            "delete it whole and run `paw fetch` to re-pin "
            "explicitly.");
    };
    const auto parseString = [](const std::string& value,
                                std::string* out) {
        if (value.size() < 2 || value.front() != '"' ||
            value.back() != '"') {
            return false;
        }
        const std::string inner = value.substr(1, value.size() - 2);
        if (inner.find_first_of("\"\\") != std::string::npos) {
            return false;
        }
        *out = inner;
        return true;
    };

    bool sawVersion = false;
    std::string currentName;
    PriorLockEntry current;
    bool inEntry = false;
    bool seenName = false, seenVersion = false, seenSource = false,
         seenSha = false, seenDeps = false;
    const auto finishEntry = [&](size_t line) {
        if (!inEntry) return;
        if (!seenName || !seenVersion || !seenSource || !seenSha ||
            !seenDeps) {
            fail(line, "a [[package]] entry is missing one of "
                       "name, version, source, sha256, "
                       "dependencies.");
        }
        if (!entries.empty() &&
            entries.rbegin()->first >= currentName) {
            fail(line, "entries must be sorted by package name "
                       "and unique ('" +
                           entries.rbegin()->first + "' before '" +
                           currentName + "').");
        }
        entries[currentName] = current;
        inEntry = false;
    };

    std::istringstream lines(text);
    std::string raw;
    size_t lineNumber = 0;
    while (std::getline(lines, raw)) {
        ++lineNumber;
        const std::string line = trimCopy(raw);
        if (line.empty() || line.front() == '#') continue;
        if (line == "[[package]]") {
            if (!sawVersion) {
                fail(lineNumber,
                     "the first entry must be `version = 1`.");
            }
            finishEntry(lineNumber);
            currentName.clear();
            current = PriorLockEntry{};
            seenName = seenVersion = seenSource = seenSha =
                seenDeps = false;
            inEntry = true;
            continue;
        }
        const size_t equal = line.find('=');
        if (equal == std::string::npos) {
            fail(lineNumber, "expected `key = value` or "
                             "`[[package]]`, got '" + line + "'.");
        }
        const std::string key = trimCopy(line.substr(0, equal));
        const std::string value = trimCopy(line.substr(equal + 1));
        if (!inEntry) {
            if (key != "version" || sawVersion) {
                fail(lineNumber, "only `version = 1` may appear "
                                 "before the first [[package]].");
            }
            if (value != "1") {
                fail(lineNumber,
                     "lock format version '" + value +
                     "' is not supported by this Paw (it writes "
                     "version 1).");
            }
            sawVersion = true;
            continue;
        }
        if (key == "dependencies") {
            if (seenDeps) {
                fail(lineNumber, "duplicate key 'dependencies'.");
            }
            seenDeps = true;
            if (value.size() < 2 || value.front() != '[' ||
                value.back() != ']') {
                fail(lineNumber, "dependencies must be a list "
                                 "like [\"other 0.2.0\"].");
            }
            const std::string inner =
                trimCopy(value.substr(1, value.size() - 2));
            size_t itemStart = 0;
            while (!inner.empty() && itemStart <= inner.size()) {
                const size_t comma = inner.find(',', itemStart);
                const std::string item = trimCopy(inner.substr(
                    itemStart,
                    comma == std::string::npos
                        ? std::string::npos
                        : comma - itemStart));
                std::string dep;
                if (!parseString(item, &dep)) {
                    fail(lineNumber, "dependency '" + item +
                                         "' must be a quoted "
                                         "\"name version\" pair.");
                }
                const size_t space = dep.find(' ');
                if (space == std::string::npos ||
                    !isDependencyName(dep.substr(0, space)) ||
                    !isExactVersion(dep.substr(space + 1))) {
                    fail(lineNumber, "dependency '" + dep +
                                         "' must be \"name "
                                         "MAJOR.MINOR.PATCH\".");
                }
                if (!current.dependencies.empty() &&
                    current.dependencies.back() >= dep) {
                    fail(lineNumber,
                         "dependencies must be sorted and "
                         "unique.");
                }
                current.dependencies.push_back(dep);
                if (comma == std::string::npos) break;
                itemStart = comma + 1;
            }
            continue;
        }
        std::string parsed;
        if (!parseString(value, &parsed)) {
            fail(lineNumber, "key '" + key +
                                 "' must be a double-quoted "
                                 "string without escapes.");
        }
        if (key == "name") {
            if (seenName) fail(lineNumber, "duplicate key 'name'.");
            seenName = true;
            if (!isDependencyName(parsed)) {
                fail(lineNumber, "package name '" + parsed +
                                     "' is not a lowercase "
                                     "dependency name.");
            }
            currentName = parsed;
        } else if (key == "version") {
            if (seenVersion) {
                fail(lineNumber, "duplicate key 'version'.");
            }
            seenVersion = true;
            if (!isExactVersion(parsed)) {
                fail(lineNumber, "version '" + parsed +
                                     "' is not an exact "
                                     "MAJOR.MINOR.PATCH version.");
            }
            current.version = parsed;
        } else if (key == "source") {
            if (seenSource) {
                fail(lineNumber, "duplicate key 'source'.");
            }
            seenSource = true;
            if (!isPriorLockSource(parsed)) {
                fail(lineNumber, "source '" + parsed +
                                     "' must be \"registry\" or "
                                     "\"git+<url>#<40-hex "
                                     "revision>\" with a fetchable "
                                     "URL.");
            }
            current.source = parsed;
        } else if (key == "sha256") {
            if (seenSha) fail(lineNumber, "duplicate key 'sha256'.");
            seenSha = true;
            if (!isLowerHexOf(parsed, 64)) {
                fail(lineNumber, "sha256 must be 64 lowercase "
                                 "hex digits.");
            }
            current.sha256 = parsed;
        } else {
            fail(lineNumber, "unknown key '" + key +
                                 "' in [[package]] (keys are "
                                 "name, version, source, sha256, "
                                 "dependencies).");
        }
    }
    finishEntry(lineNumber);
    if (!sawVersion) {
        fail(1, "the first entry must be `version = 1`.");
    }
    // Closed graph, no self-dependency, DAG -- same rules as
    // claw, checked iteratively so a tampered deep chain is
    // a named error, not stack depth.
    for (const auto& [name, entry] : entries) {
        for (const auto& dep : entry.dependencies) {
            const size_t space = dep.find(' ');
            const std::string depName = dep.substr(0, space);
            if (depName == name) {
                fail(1, "package '" + name +
                            "' depends on itself.");
            }
            const auto it = entries.find(depName);
            if (it == entries.end() ||
                it->second.version != dep.substr(space + 1)) {
                fail(1, "package '" + name + "' depends on '" +
                            dep +
                            "', which paw.lock does not lock at "
                            "that version; the lockfile must "
                            "cover the whole graph.");
            }
        }
    }
    std::map<std::string, int> state;
    for (const auto& [rootName, rootEntry] : entries) {
        (void)rootEntry;
        if (state[rootName] != 0) continue;
        std::vector<std::pair<std::string, size_t>> stack;
        stack.emplace_back(rootName, 0);
        state[rootName] = 1;
        while (!stack.empty()) {
            auto& [name, nextDep] = stack.back();
            const auto& deps = entries[name].dependencies;
            if (nextDep >= deps.size()) {
                state[name] = 2;
                stack.pop_back();
                continue;
            }
            const std::string& dep = deps[nextDep++];
            const std::string depName =
                dep.substr(0, dep.find(' '));
            if (state[depName] == 1) {
                fail(1, "the locked graph has a dependency "
                        "cycle through '" + depName +
                        "'; packages must form a DAG.");
            }
            if (state[depName] == 0) {
                state[depName] = 1;
                stack.emplace_back(depName, 0);
            }
        }
    }
    return entries;
}

class Fetcher {
  public:
    Fetcher(std::filesystem::path projectRoot,
            std::function<void(const std::string&)> note)
        : projectRoot_(std::move(projectRoot)),
          note_(std::move(note)),
          cacheRoot_(pawHomeDir() / "cache" / "packages"),
          tmpRoot_(pawHomeDir() / "tmp") {}

    FetchReport run() {
        const auto manifestPath = projectRoot_ / "claw.toml";
        std::error_code ec;
        if (!std::filesystem::is_regular_file(manifestPath, ec)) {
            throw PawError(
                "no claw.toml in '" + pathText(projectRoot_) +
                "'. Hint: run `paw fetch` in a project folder "
                "holding claw.toml, or pass the project folder: "
                "paw fetch <folder>.");
        }
        const Manifest root = loadManifest(manifestPath);
        rootName_ = root.name;
        priorLock_ = readPriorLock(projectRoot_ / "paw.lock");
        // Package identity is project.name, not the folder
        // name (ratified 2027-01-01): register the root
        // package itself, so a dependency claiming the root's
        // name -- or the root folder under another name -- is
        // the duplicate-name error naming both paths, exactly
        // as in the graph claw loads. Two folders with the
        // same basename at different paths are fine when
        // their project.name values differ.
        const auto rootPath = std::filesystem::weakly_canonical(
            std::filesystem::absolute(projectRoot_, ec), ec);
        pathPackagesByName_[root.name] = rootPath;
        pathPackageNameByRoot_[pathText(rootPath)] = root.name;
        pathPackageVersionByName_[root.name] = root.version;
        pathStack_.emplace_back(root.name, rootPath);
        walkManifest(root, projectRoot_, "the root project");
        pathStack_.pop_back();
        writeLock();
        FetchReport report;
        report.fetched = fetched_;
        report.cached = cached_;
        report.locked = locked_.size();
        return report;
    }

  private:
    // Queue every dependency of one manifest. `owner` names
    // the declaring package in diagnostics. Path dependencies
    // are walked read-only (their git dependencies must be
    // locked too); `insideFetched` marks a manifest that came
    // from the cache, where a path dependency cannot resolve.
    void walkManifest(const Manifest& manifest,
                      const std::filesystem::path& manifestDir,
                      const std::string& owner,
                      bool insideFetched = false) {
        for (const auto& [name, spec] : manifest.dependencies) {
            if (!spec.git.empty()) {
                fetchGit(name, spec, owner);
            } else if (!spec.path.empty()) {
                if (insideFetched) {
                    throw PawError(
                        "fetched package " + owner +
                        " declares path dependency '" + name +
                        "' (path = \"" + spec.path +
                        "\"), which cannot resolve inside the "
                        "immutable cache. Hint: the package "
                        "must declare '" + name +
                        "' as a git dependency pinned by tag or "
                        "rev so Paw can fetch it.");
                }
                walkPathDependency(name, spec, manifestDir, owner);
            } else {
                throw PawError(
                    "dependency '" + name + "' of " + owner +
                    " declares registry version " + spec.version +
                    ", but the Paw registry does not exist yet "
                    "(staged), so there is nothing to fetch it "
                    "from. Hint: declare it as a git dependency "
                    "pinned by tag or rev: " +
                    name + " = { git = \"...\", tag = \"v" +
                    spec.version +
                    "\" }, or as a local path dependency.");
            }
        }
    }

    void walkPathDependency(const std::string& name,
                            const DependencySpec& spec,
                            const std::filesystem::path& manifestDir,
                            const std::string& owner) {
        std::filesystem::path root = pathFromUtf8(spec.path);
        if (root.is_relative()) root = manifestDir / root;
        std::error_code ec;
        root = std::filesystem::weakly_canonical(
            std::filesystem::absolute(root, ec), ec);
        if (!std::filesystem::is_regular_file(root / "claw.toml", ec)) {
            throw PawError(
                "path dependency '" + name + "' of " + owner +
                " at '" + pathText(root) +
                "' is not a package folder with claw.toml. "
                "Hint: point path at the library package root "
                "(relative to the declaring claw.toml).");
        }
        // One name, one package, in every source form and
        // every walk order: the root project's own name, a
        // fetched git package, and a path package at a
        // different root are all collisions in the graph claw
        // loads, whether or not anything imports the name.
        if (name == rootName_) {
            // Name both folders: package identity is
            // project.name, so the collision is between the
            // root project and this dependency root, not
            // between two folder names.
            throw PawError(
                "dependency '" + name + "' of " + owner +
                " at '" + pathText(root) +
                "' has the root project's own name (the root "
                "project at '" +
                pathText(std::filesystem::weakly_canonical(
                    std::filesystem::absolute(projectRoot_, ec), ec)) +
                "'); a package cannot depend on itself. "
                "Hint: rename one package (its project.name "
                "and every declaration of it); one name has "
                "one version in a graph.");
        }
        if (locked_.count(name) != 0) {
            throw PawError(
                "dependency '" + name +
                "' is declared both as a git dependency and as "
                "a path dependency in one graph ('" +
                pathText(root) +
                "' and the fetched package in the Paw cache); "
                "one name has one version in a graph. Hint: "
                "align the declarations to one source, or "
                "rename one package (its project.name and "
                "every declaration of it).");
        }
        // A cycle (including a package depending on itself)
        // is not a graph that can build, naming the chain of
        // folders that closes the loop.
        for (const auto& [stackName, stackRoot] : pathStack_) {
            if (stackRoot != root) continue;
            std::string chain;
            for (const auto& [chainName, chainRoot] : pathStack_) {
                if (!chain.empty()) chain += " -> ";
                chain += chainName + " ('" + pathText(chainRoot) +
                         "')";
            }
            chain += " -> " + name + " ('" + pathText(root) + "')";
            throw PawError(
                "dependency cycle in one graph: " + chain +
                "; a package cannot (transitively) depend on "
                "itself, and '" + stackName +
                "' is already being walked from '" +
                pathText(stackRoot) +
                "'. Hint: break the cycle; shared code "
                "belongs in a third package both sides depend "
                "on, or remove the self-dependency from "
                "claw.toml.");
        }
        // Duplicate project.name at two roots, or one root
        // under two names: both are the identity error, and
        // neither may hide behind "already walked".
        const auto byName = pathPackagesByName_.find(name);
        if (byName != pathPackagesByName_.end()) {
            if (byName->second != root) {
                throw PawError(
                    "dependency '" + name +
                    "' resolves to two different path "
                    "packages in one graph ('" +
                    pathText(byName->second) +
                    "' and '" + pathText(root) +
                    "'); a package is its project.name, not "
                    "its folder, and one project.name has one "
                    "package in a graph. Hint: rename one "
                    "package (its project.name in claw.toml "
                    "and every dependency declaration of it), "
                    "or align the declarations to point at one "
                    "package.");
            }
            if (!spec.version.empty() &&
                spec.version !=
                    pathPackageVersionByName_[name]) {
                throw PawError(
                    "path dependency '" + name + "' of " + owner +
                    " declares version " + spec.version +
                    " but the package at '" + pathText(root) +
                    "' is version " +
                    pathPackageVersionByName_[name] +
                    ". Hint: update the version assertion in "
                    "claw.toml, or point path at the matching "
                    "package.");
            }
            note_("path dependency " + name + " (local, already "
                  "walked)");
            return;
        }
        const auto byRoot =
            pathPackageNameByRoot_.find(pathText(root));
        if (byRoot != pathPackageNameByRoot_.end()) {
            throw PawError(
                "package at '" + pathText(root) +
                "' is already in the graph as '" + byRoot->second +
                "'; one package has one name in a graph "
                "(rename is not supported yet), so it cannot "
                "also be declared as '" + name +
                "'. Hint: declare it as '" + byRoot->second +
                "' everywhere.");
        }
        const Manifest manifest = loadManifest(root / "claw.toml");
        if (manifest.name != name) {
            throw PawError(
                "path dependency '" + name + "' points at package '" +
                manifest.name + "' in '" + pathText(root) +
                "'; the dependency name must match project.name "
                "(rename is not supported yet). Hint: declare "
                "it as " +
                manifest.name + " = { path = \"...\" }, or "
                "rename the package in its claw.toml.");
        }
        if (manifest.entry != "lib.cat" ||
            !std::filesystem::is_regular_file(root / "lib.cat", ec)) {
            throw PawError(
                "path dependency '" + name + "' of " + owner +
                " at '" + pathText(root) +
                "' is not a library package (entry = \"" +
                manifest.entry +
                "\"); only a library package (entry = "
                "\"lib.cat\" with a root lib.cat gate) can be "
                "a dependency. Hint: set entry = \"lib.cat\" "
                "in its claw.toml, or remove the dependency.");
        }
        // The version assertion is checked for every
        // declaration, including a diamond re-visit: load
        // order must never decide whether a wrong assertion
        // passes (same rule as claw).
        if (!spec.version.empty() &&
            spec.version != manifest.version) {
            throw PawError(
                "path dependency '" + name + "' of " + owner +
                " declares version " + spec.version +
                " but the package at '" + pathText(root) +
                "' is version " + manifest.version +
                ". Hint: update the version assertion in "
                "claw.toml, or point path at the matching "
                "package.");
        }
        pathPackagesByName_[name] = root;
        pathPackageNameByRoot_[pathText(root)] = name;
        pathPackageVersionByName_[name] = manifest.version;
        note_("path dependency " + name + " " + manifest.version +
              " (local, not fetched)");
        pathStack_.emplace_back(name, root);
        try {
            walkManifest(manifest, root, "'" + name + "'");
        } catch (...) {
            pathStack_.pop_back();
            throw;
        }
        pathStack_.pop_back();
    }

    void fetchGit(const std::string& name, const DependencySpec& spec,
                  const std::string& owner) {
        // One name, one package, in every walk order (the
        // path-first order reaches here with the name already
        // claimed by a path package or the root project).
        if (name == rootName_) {
            std::error_code ec;
            throw PawError(
                "dependency '" + name + "' of " + owner +
                " (git = \"" + spec.git +
                "\") has the root project's own name (the "
                "root project at '" +
                pathText(std::filesystem::weakly_canonical(
                    std::filesystem::absolute(projectRoot_, ec), ec)) +
                "'); a package cannot depend on itself. "
                "Hint: rename one package (its project.name "
                "and every declaration of it); one name has "
                "one version in a graph.");
        }
        // A git dependency claiming a path package's name
        // collides in the graph claw
        // loads, whichever declaration is walked first; name
        // both sides before any clone starts.
        const auto pathClaim = pathPackagesByName_.find(name);
        if (pathClaim != pathPackagesByName_.end()) {
            throw PawError(
                "dependency '" + name + "' of " + owner +
                " is declared both as a path dependency ('" +
                pathText(pathClaim->second) +
                "') and as a git dependency (" + spec.git +
                "); the graph already holds package '" + name +
                "' at '" + pathText(pathClaim->second) +
                "'; a package is its project.name, not its "
                "folder, and one project.name has one package "
                "in a graph. Hint: align the declarations to "
                "one source, or rename one package (its "
                "project.name and every declaration of it).");
        }
        if (inProgress_.count(name) != 0) {
            throw PawError(
                "dependency cycle through '" + name +
                "': a package cannot (transitively) depend on "
                "itself. Hint: break the cycle; shared code "
                "belongs in a third package both depend on.");
        }
        const auto existing = locked_.find(name);
        if (existing != locked_.end()) {
            // Already resolved in this run: the second
            // declaration must pin the same source, or the
            // graph would carry two versions of one name.
            const std::string wantPrefix = "git+" + spec.git + "#";
            const bool sameUrl =
                existing->second.source.rfind(wantPrefix, 0) == 0;
            const bool sameRev =
                spec.rev.empty() ||
                existing->second.source == wantPrefix + spec.rev;
            // A tag declaration merges only with the identical
            // tag: against a rev pin (declaredTag empty) or a
            // different tag it could resolve elsewhere, and
            // Paw does not guess.
            const bool sameTag =
                spec.tag.empty() ||
                spec.tag == existing->second.declaredTag;
            if (!sameUrl || !sameRev || !sameTag) {
                throw PawError(
                    "dependency '" + name + "' of " + owner +
                    " is pinned two different ways in one graph "
                    "('" +
                    existing->second.source + "' and git+" +
                    spec.git +
                    (spec.rev.empty() ? " tag " + spec.tag
                                      : "#" + spec.rev) +
                    "'); one name has one version in a graph. "
                    "Hint: align the declarations to one pin.");
            }
            return;
        }
        inProgress_.insert(name);
        struct Guard {
            Fetcher* self;
            std::string name;
            ~Guard() { self->inProgress_.erase(name); }
        } guard{this, name};

        const std::string pin = spec.tag.empty()
                                    ? "rev " + spec.rev.substr(0, 12)
                                    : "tag " + spec.tag;
        note_("fetching " + name + " from " + spec.git + " (" + pin +
              ")");
        std::error_code ec;
        std::filesystem::create_directories(tmpRoot_, ec);
        const auto scratch = tmpRoot_ /
            ("paw-fetch-" + name + "-" +
             std::to_string(processId()) +
             "-" + std::to_string(++scratchCounter_));
        removeTreeQuietly(scratch);
        struct ScratchGuard {
            std::filesystem::path path;
            ~ScratchGuard() { removeTreeQuietly(path); }
        } scratchGuard{scratch};

        gitOrFail({"git", "-c", "protocol.ext.allow=never", "clone",
                   "--no-checkout", "--quiet", "--", spec.git,
                   pathText(scratch)},
                  "cloning dependency '" + name + "' from " +
                      spec.git);
        const std::string revSpec =
            spec.tag.empty() ? spec.rev + "^{commit}"
                             : "refs/tags/" + spec.tag + "^{commit}";
        const GitResult resolved = gitOrFail(
            {"git", "-C", pathText(scratch), "rev-parse", "--verify",
             "--quiet", revSpec},
            "resolving " + pin + " of dependency '" + name + "'");
        const std::string revision = trimCopy(resolved.out);
        if (!isFullRevision(revision)) {
            throw PawError(
                "dependency '" + name + "' " + pin +
                " did not resolve to a full revision in " +
                spec.git +
                ". Hint: check the tag exists in that "
                "repository, or pin a full rev.");
        }
        if (!spec.rev.empty() && revision != spec.rev) {
            throw PawError("dependency '" + name + "' rev " +
                           spec.rev + " resolved to " + revision +
                           "; refusing a different pin than "
                           "declared.");
        }
        // Extract the exact committed blobs: a package's
        // .gitattributes (ident, text/eol, filter) and the
        // user's git config (core.autocrlf) must not rewrite
        // source between the repository and the cache, or
        // the same pin would checksum differently on
        // different machines. $GIT_DIR/info/attributes has
        // the highest attribute precedence, so unsetting the
        // transforming attributes there makes checkout
        // byte-exact; the -c pins cover config-driven
        // conversion for anything attributes do not name.
        {
            const auto infoDir = scratch / ".git" / "info";
            std::filesystem::create_directories(infoDir, ec);
            writeFileBytes(infoDir / "attributes",
                           "* -text -ident -filter -eol\n");
        }
        gitOrFail({"git", "-c", "core.autocrlf=false", "-c",
                   "core.eol=lf", "-C", pathText(scratch),
                   "checkout", "--quiet", "--detach", revision},
                  "checking out " + pin + " of dependency '" + name +
                      "'");

        // The fetched tree must be the library package it
        // claims to be, before anything is cached.
        if (!std::filesystem::is_regular_file(scratch / "claw.toml",
                                              ec)) {
            throw PawError(
                "git dependency '" + name + "' from " + spec.git +
                " (" + pin +
                ") has no claw.toml at its root; it is not a "
                "Cat package. Hint: point git at the package "
                "repository root.");
        }
        const Manifest manifest = loadManifest(scratch / "claw.toml");
        if (manifest.name != name) {
            throw PawError(
                "git dependency '" + name + "' fetched package '" +
                manifest.name +
                "'; the dependency name must match project.name "
                "(rename is not supported yet). Hint: declare "
                "it as " +
                manifest.name + " = { git = \"" + spec.git +
                "\", ... }.");
        }
        if (manifest.entry != "lib.cat" ||
            !std::filesystem::is_regular_file(scratch / "lib.cat",
                                              ec)) {
            throw PawError(
                "git dependency '" + name + "' from " + spec.git +
                " is not a library package (entry = \"" +
                manifest.entry +
                "\"); only a library package (entry = "
                "\"lib.cat\" with a root lib.cat gate) can be a "
                "dependency. Hint: the package must declare "
                "entry = \"lib.cat\" in claw.toml.");
        }
        if (!isExactVersion(manifest.version)) {
            throw PawError(
                "git dependency '" + name + "' declares version '" +
                manifest.version +
                "', which is not an exact MAJOR.MINOR.PATCH "
                "version; paw.lock pins exact versions. Hint: "
                "the package must set an exact version in "
                "claw.toml.");
        }

        const std::vector<TreeFile> files =
            scanTree(scratch, "'" + name + "'");
        const std::string sha256 = treeChecksum(files);
        const std::string source = "git+" + spec.git + "#" + revision;

        // Immutability across fetches: a name+version already
        // locked with a different checksum means the contents
        // moved under a published version (tag moved, or the
        // lock/cache was tampered with). Never rewrite that
        // silently.
        const auto prior = priorLock_.find(name);
        if (prior != priorLock_.end() &&
            prior->second.version == manifest.version &&
            prior->second.sha256 != sha256) {
            throw PawError(
                "dependency '" + name + " " + manifest.version +
                "' is already locked in paw.lock with checksum " +
                prior->second.sha256.substr(0, 12) +
                "... but " + pin + " now fetches checksum " +
                sha256.substr(0, 12) +
                "...; a published version's contents never "
                "change silently. Hint: bump the package "
                "version, or if this change is intentional, "
                "delete paw.lock and fetch again to re-pin "
                "explicitly.");
        }

        installToCache(name, manifest.version, sha256, files);

        LockedPackage locked;
        locked.name = name;
        locked.version = manifest.version;
        locked.source = source;
        locked.sha256 = sha256;
        locked.declaredTag = spec.tag;
        // Register before walking transitive dependencies so
        // a diamond reaches the already-resolved check above;
        // the in-progress set, checked first, still rejects
        // true cycles.
        locked_[name] = locked;
        try {
            walkManifest(manifest, scratch, "'" + name + "'", true);
        } catch (...) {
            locked_.erase(name);
            throw;
        }
        // Locked edges: exactly the fetched dependencies this
        // package declares (git form; path/version forms were
        // rejected by name in the walk).
        for (const auto& [depName, depSpec] : manifest.dependencies) {
            if (depSpec.git.empty()) continue;
            const auto dep = locked_.find(depName);
            if (dep == locked_.end()) {
                throw PawError("internal: transitive dependency '" +
                               depName + "' of '" + name +
                               "' was not locked.");
            }
            locked_[name].dependencies.insert(depName + " " +
                                              dep->second.version);
        }
    }

    void installToCache(const std::string& name,
                        const std::string& version,
                        const std::string& sha256,
                        const std::vector<TreeFile>& files) {
        const auto destination =
            cacheRoot_ / (name + "-" + version + "-" + sha256);
        std::error_code ec;
        if (std::filesystem::is_symlink(destination, ec) ||
            (std::filesystem::exists(destination, ec) &&
             !std::filesystem::is_directory(destination, ec))) {
            // The checksum-named cache folder must be a real
            // folder Paw installed, never a link out of the
            // cache (claw refuses a symlinked cache root too)
            // or a stray file squatting on the name.
            throw PawError(
                "cached package '" + name + " " + version +
                "' at '" + pathText(destination) +
                "' is not a real cache folder (it is a link "
                "or a file); the immutable cache was "
                "modified. Hint: delete that entry and run "
                "`paw fetch` again to restore it.");
        }
        if (std::filesystem::is_directory(destination, ec)) {
            // Idempotent re-fetch: the cached tree must still
            // hash to the checksum its folder name claims.
            const std::vector<TreeFile> cachedFiles =
                scanTree(destination, "'" + name + "' (cache)", true);
            const std::string cachedSha = treeChecksum(cachedFiles);
            if (cachedSha != sha256) {
                throw PawError(
                    "cached package '" + name + " " + version +
                    "' at '" + pathText(destination) +
                    "' hashes to " + cachedSha.substr(0, 12) +
                    "... but its folder name pins " +
                    sha256.substr(0, 12) +
                    "...; the immutable cache was modified. "
                    "Hint: delete that cache folder and run "
                    "`paw fetch` again to restore it.");
            }
            ++cached_;
            note_("cached " + name + " " + version + " (sha256 " +
                  sha256.substr(0, 12) + "..., already present)");
            return;
        }
        std::filesystem::create_directories(cacheRoot_, ec);
        if (ec) {
            throw PawError("cannot create Paw cache at '" +
                           pathText(cacheRoot_) + "'.");
        }
        const auto staged = cacheRoot_ /
            (name + "-" + version + "-" + sha256 + ".tmp-" +
             std::to_string(processId()) +
             "-" + std::to_string(++scratchCounter_));
        removeTreeQuietly(staged);
        struct StagedGuard {
            std::filesystem::path path;
            bool keep = false;
            ~StagedGuard() {
                if (!keep) removeTreeQuietly(path);
            }
        } stagedGuard{staged};
        for (const auto& file : files) {
            const auto target = staged / file.relative;
            std::filesystem::create_directories(target.parent_path(),
                                                ec);
            if (ec) {
                throw PawError("cannot create '" +
                               pathText(target.parent_path()) + "'.");
            }
            writeFileBytes(target, readFileBytes(file.absolute));
        }
        // Verify the staged copy before it becomes the cache:
        // what is renamed in must hash to the pinned checksum.
        const std::string stagedSha =
            treeChecksum(scanTree(staged, "'" + name + "' (staged)", true));
        if (stagedSha != sha256) {
            throw PawError(
                "staged copy of '" + name +
                "' does not hash to the fetched checksum; "
                "refusing to cache it.");
        }
        makeReadOnly(staged);
        std::filesystem::rename(staged, destination, ec);
        if (ec) {
            // Another fetch may have installed the same package
            // first; that is success if it verifies.
            if (std::filesystem::is_directory(destination, ec)) {
                const std::string cachedSha = treeChecksum(
                    scanTree(destination, "'" + name + "' (cache)", true));
                if (cachedSha == sha256) {
                    ++cached_;
                    note_("cached " + name + " " + version +
                          " (sha256 " + sha256.substr(0, 12) +
                          "..., already present)");
                    return;
                }
            }
            throw PawError("cannot install '" + name +
                           "' into the Paw cache at '" +
                           pathText(destination) + "': " +
                           ec.message() + ".");
        }
        stagedGuard.keep = true;
        ++fetched_;
        note_("cached " + name + " " + version + " (sha256 " +
              sha256.substr(0, 12) + "...)");
    }

    void writeLock() {
        std::string text =
            "# paw.lock -- generated by Paw; do not edit.\n"
            "version = 1\n";
        for (const auto& [name, locked] : locked_) {
            text += "\n[[package]]\n";
            text += "name = \"" + locked.name + "\"\n";
            text += "version = \"" + locked.version + "\"\n";
            text += "source = \"" + locked.source + "\"\n";
            text += "sha256 = \"" + locked.sha256 + "\"\n";
            text += "dependencies = [";
            bool first = true;
            for (const auto& dep : locked.dependencies) {
                if (!first) text += ", ";
                first = false;
                text += "\"" + dep + "\"";
            }
            text += "]\n";
            (void)name;
        }
        const auto lockPath = projectRoot_ / "paw.lock";
        // Stage beside the lock and rename over it, but
        // never through a pre-planted name: a cloned project
        // could carry a paw.lock.tmp symlink pointing at a
        // file outside the project, and truncating through
        // it would destroy that file. The staged file is
        // created exclusively (O_EXCL, no follow) under a
        // per-process name, retrying past collisions.
        std::filesystem::path stagedPath;
        bool stagedWritten = false;
        for (int attempt = 0; attempt < 100 && !stagedWritten;
             ++attempt) {
            stagedPath = projectRoot_ /
                ("paw.lock.tmp-" + std::to_string(processId()) +
                 "-" + std::to_string(++scratchCounter_));
#ifdef _WIN32
            // CREATE_NEW is the O_EXCL form: a pre-planted
            // staged name (link or file) fails the create
            // instead of being truncated through, and the
            // retry picks the next per-process name.
            HANDLE stagedFile = ::CreateFileW(
                stagedPath.wstring().c_str(), GENERIC_WRITE, 0,
                nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (stagedFile == INVALID_HANDLE_VALUE) {
                if (::GetLastError() == ERROR_FILE_EXISTS ||
                    ::GetLastError() == ERROR_ALREADY_EXISTS) {
                    continue;
                }
                throw PawError("cannot write paw.lock at '" +
                               pathText(lockPath) +
                               "' (Windows error " +
                               std::to_string(::GetLastError()) +
                               ").");
            }
            DWORD writtenBytes = 0;
            const BOOL writeOk = ::WriteFile(
                stagedFile, text.data(),
                static_cast<DWORD>(text.size()), &writtenBytes,
                nullptr);
            const BOOL closeOk = ::CloseHandle(stagedFile);
            if (!writeOk || !closeOk ||
                writtenBytes != text.size()) {
                std::error_code removeEc;
                std::filesystem::remove(stagedPath, removeEc);
                throw PawError("cannot write paw.lock at '" +
                               pathText(lockPath) + "'.");
            }
            stagedWritten = true;
#else
            const int fd = ::open(stagedPath.c_str(),
                                  O_WRONLY | O_CREAT | O_EXCL |
                                      O_NOFOLLOW,
                                  0644);
            if (fd < 0) {
                if (errno == EEXIST) continue;
                throw PawError("cannot write paw.lock at '" +
                               pathText(lockPath) + "': " +
                               std::strerror(errno) + ".");
            }
            size_t written = 0;
            bool writeOk = true;
            while (written < text.size()) {
                const ssize_t chunk = ::write(
                    fd, text.data() + written,
                    text.size() - written);
                if (chunk <= 0) {
                    if (errno == EINTR) continue;
                    writeOk = false;
                    break;
                }
                written += static_cast<size_t>(chunk);
            }
            const int closeResult = ::close(fd);
            if (!writeOk || closeResult != 0) {
                std::error_code removeEc;
                std::filesystem::remove(stagedPath, removeEc);
                throw PawError("cannot write paw.lock at '" +
                               pathText(lockPath) + "'.");
            }
            stagedWritten = true;
#endif
        }
        if (!stagedWritten) {
            throw PawError("cannot write paw.lock at '" +
                           pathText(lockPath) +
                           "': no free staged file name beside "
                           "it.");
        }
        std::error_code ec;
        std::filesystem::rename(stagedPath, lockPath, ec);
        if (ec) {
            std::filesystem::remove(stagedPath, ec);
            throw PawError("cannot write paw.lock at '" +
                           pathText(lockPath) + "': " + ec.message() +
                           ".");
        }
        note_("wrote paw.lock (" +
              std::to_string(locked_.size()) +
              (locked_.size() == 1 ? " package)" : " packages)"));
    }

    std::filesystem::path projectRoot_;
    std::function<void(const std::string&)> note_;
    std::filesystem::path cacheRoot_;
    std::filesystem::path tmpRoot_;
    std::map<std::string, LockedPackage> locked_;
    std::map<std::string, PriorLockEntry> priorLock_;
    std::set<std::string> inProgress_;
    // Declared path-graph identity by project.name and by
    // canonical root, root package included (see run()).
    std::map<std::string, std::filesystem::path>
        pathPackagesByName_;
    std::map<std::string, std::string> pathPackageNameByRoot_;
    std::map<std::string, std::string>
        pathPackageVersionByName_;
    std::vector<std::pair<std::string, std::filesystem::path>>
        pathStack_;
    std::string rootName_;
    size_t fetched_ = 0;
    size_t cached_ = 0;
    size_t scratchCounter_ = 0;
};

} // namespace

std::filesystem::path pawHomeDir() {
    if (const auto env = envPath("PAW_HOME")) return *env;
    if (const auto home = envPath("HOME")) return *home / ".paw";
    if (const auto profile = envPath("USERPROFILE")) {
        return *profile / ".paw";
    }
    return std::filesystem::path(".paw");
}

FetchReport fetchProject(
    const std::filesystem::path& projectRoot,
    const std::function<void(const std::string&)>& note) {
    Fetcher fetcher(projectRoot, note);
    return fetcher.run();
}

} // namespace paw
