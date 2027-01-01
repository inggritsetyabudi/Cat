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
#include <utility>
#include <vector>

#ifndef _WIN32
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

std::optional<std::filesystem::path> envPath(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') return std::nullopt;
    return std::filesystem::path(value);
}

long long processId() {
#ifdef _WIN32
    return 0;
#else
    return static_cast<long long>(getpid());
#endif
}

std::string readFileBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw PawError("cannot read '" + path.string() + "'.");
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

void writeFileBytes(const std::filesystem::path& path,
                    const std::string& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw PawError("cannot write '" + path.string() + "'.");
    }
    output << bytes;
    output.flush();
    if (!output) {
        throw PawError("cannot write '" + path.string() + "'.");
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

GitResult runGit(const std::vector<std::string>& args) {
#ifdef _WIN32
    (void)args;
    throw PawError(
        "`paw fetch` git fetching is not implemented on Windows "
        "yet (staged; GNU/Linux x86_64 is the proven target). "
        "Hint: fetch on Linux, or declare the dependency with "
        "a local path.");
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
// `origin` names the package in diagnostics.
std::vector<TreeFile> scanTree(const std::filesystem::path& root,
                               const std::string& origin) {
    std::vector<TreeFile> files;
    uint64_t totalBytes = 0;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(
        root, std::filesystem::directory_options::none, ec);
    if (ec) {
        throw PawError("cannot read package tree at '" +
                       root.string() + "' (" + origin + ").");
    }
    for (const auto& entry : it) {
        const std::filesystem::path relativePath =
            std::filesystem::relative(entry.path(), root, ec);
        if (ec) {
            throw PawError("cannot read package tree at '" +
                           root.string() + "' (" + origin + ").");
        }
        const std::string relative = relativePath.generic_string();
        if (relative == ".git" ||
            relative.rfind(".git/", 0) == 0) {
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
        if (entry.is_directory(ec)) continue;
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
            throw PawError("cannot stat '" + entry.path().string() +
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
            throw PawError("cannot read '" + file.absolute.string() +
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
            throw PawError("file '" + file.absolute.string() +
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

// An existing paw.lock entry, read leniently: fetch only
// needs the immutability check (same name+version must keep
// its checksum), claw validates the format strictly.
struct PriorLockEntry {
    std::string version;
    std::string sha256;
};

std::map<std::string, PriorLockEntry> readPriorLock(
    const std::filesystem::path& lockPath) {
    std::map<std::string, PriorLockEntry> entries;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(lockPath, ec)) return entries;
    const std::string text = readFileBytes(lockPath);
    std::string name;
    PriorLockEntry current;
    const auto flush = [&]() {
        if (!name.empty() && !current.version.empty() &&
            !current.sha256.empty()) {
            entries[name] = current;
        }
        name.clear();
        current = PriorLockEntry{};
    };
    std::istringstream lines(text);
    std::string raw;
    while (std::getline(lines, raw)) {
        const std::string line = trimCopy(raw);
        if (line == "[[package]]") {
            flush();
            continue;
        }
        const size_t equal = line.find('=');
        if (equal == std::string::npos) continue;
        const std::string key = trimCopy(line.substr(0, equal));
        std::string value = trimCopy(line.substr(equal + 1));
        if (value.size() >= 2 && value.front() == '"' &&
            value.back() == '"') {
            value = value.substr(1, value.size() - 2);
        }
        if (key == "name") name = value;
        if (key == "version" && !name.empty()) current.version = value;
        if (key == "sha256") current.sha256 = value;
    }
    flush();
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
                "no claw.toml in '" + projectRoot_.string() +
                "'. Hint: run `paw fetch` in a project folder "
                "holding claw.toml, or pass the project folder: "
                "paw fetch <folder>.");
        }
        const Manifest root = loadManifest(manifestPath);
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
        pathPackageNameByRoot_[rootPath.string()] = root.name;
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
        std::filesystem::path root = spec.path;
        if (root.is_relative()) root = manifestDir / root;
        std::error_code ec;
        root = std::filesystem::weakly_canonical(
            std::filesystem::absolute(root, ec), ec);
        if (!std::filesystem::is_regular_file(root / "claw.toml", ec)) {
            throw PawError(
                "path dependency '" + name + "' of " + owner +
                " at '" + root.string() +
                "' is not a package folder with claw.toml. "
                "Hint: point path at the library package root "
                "(relative to the declaring claw.toml).");
        }
        // One name, one package: a path package and a fetched
        // package with the same name would collide in the
        // graph claw loads.
        if (locked_.count(name) != 0) {
            throw PawError(
                "dependency '" + name +
                "' is declared both as a git dependency and as "
                "a path dependency in one graph ('" +
                root.string() +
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
                chain += chainName + " ('" + chainRoot.string() +
                         "')";
            }
            chain += " -> " + name + " ('" + root.string() + "')";
            throw PawError(
                "dependency cycle in one graph: " + chain +
                "; a package cannot (transitively) depend on "
                "itself, and '" + stackName +
                "' is already being walked from '" +
                stackRoot.string() +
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
                    "' resolves to two different packages in "
                    "one graph ('" + byName->second.string() +
                    "' and '" + root.string() +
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
                    " but the package at '" + root.string() +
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
            pathPackageNameByRoot_.find(root.string());
        if (byRoot != pathPackageNameByRoot_.end()) {
            throw PawError(
                "package at '" + root.string() +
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
                manifest.name + "' in '" + root.string() +
                "'; the dependency name must match project.name "
                "(rename is not supported yet). Hint: declare "
                "it as " +
                manifest.name + " = { path = \"...\" }, or "
                "rename the package in its claw.toml.");
        }
        if (!spec.version.empty() &&
            spec.version != manifest.version) {
            throw PawError(
                "path dependency '" + name + "' of " + owner +
                " declares version " + spec.version +
                " but the package at '" + root.string() +
                "' is version " + manifest.version +
                ". Hint: update the version assertion in "
                "claw.toml, or point path at the matching "
                "package.");
        }
        pathPackagesByName_[name] = root;
        pathPackageNameByRoot_[root.string()] = name;
        pathPackageVersionByName_[name] = manifest.version;
        note_("path dependency " + name + " " + manifest.version +
              " (local, not fetched)");
        pathStack_.emplace_back(name, root);
        walkManifest(manifest, root, "'" + name + "'");
        pathStack_.pop_back();
    }

    void fetchGit(const std::string& name, const DependencySpec& spec,
                  const std::string& owner) {
        // A git dependency claiming the root package's name
        // or a path package's name collides in the graph claw
        // loads, whichever declaration is walked first; name
        // both sides before any clone starts.
        const auto pathClaim = pathPackagesByName_.find(name);
        if (pathClaim != pathPackagesByName_.end()) {
            throw PawError(
                "dependency '" + name + "' of " + owner +
                " is declared as a git dependency (" + spec.git +
                ") but the graph already holds package '" + name +
                "' at '" + pathClaim->second.string() +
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
                   scratch.string()},
                  "cloning dependency '" + name + "' from " +
                      spec.git);
        const std::string revSpec =
            spec.tag.empty() ? spec.rev + "^{commit}"
                             : "refs/tags/" + spec.tag + "^{commit}";
        const GitResult resolved = gitOrFail(
            {"git", "-C", scratch.string(), "rev-parse", "--verify",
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
        gitOrFail({"git", "-C", scratch.string(), "checkout",
                   "--quiet", "--detach", revision},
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
        if (std::filesystem::is_directory(destination, ec)) {
            // Idempotent re-fetch: the cached tree must still
            // hash to the checksum its folder name claims.
            const std::vector<TreeFile> cachedFiles =
                scanTree(destination, "'" + name + "' (cache)");
            const std::string cachedSha = treeChecksum(cachedFiles);
            if (cachedSha != sha256) {
                throw PawError(
                    "cached package '" + name + " " + version +
                    "' at '" + destination.string() +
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
                           cacheRoot_.string() + "'.");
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
                               target.parent_path().string() + "'.");
            }
            writeFileBytes(target, readFileBytes(file.absolute));
        }
        // Verify the staged copy before it becomes the cache:
        // what is renamed in must hash to the pinned checksum.
        const std::string stagedSha =
            treeChecksum(scanTree(staged, "'" + name + "' (staged)"));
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
                    scanTree(destination, "'" + name + "' (cache)"));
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
                           destination.string() + "': " +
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
        const auto stagedPath = projectRoot_ / "paw.lock.tmp";
        writeFileBytes(stagedPath, text);
        std::error_code ec;
        std::filesystem::rename(stagedPath, lockPath, ec);
        if (ec) {
            std::filesystem::remove(stagedPath, ec);
            throw PawError("cannot write paw.lock at '" +
                           lockPath.string() + "': " + ec.message() +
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
