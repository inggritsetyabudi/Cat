#include "claw_driver/driver_fmt.h"

#include "claw_driver/driver_fmt_internal.h"
#include "claw_driver/driver_fs.h"
#include "claw_driver/driver_internal.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_frontend/lexer/lexer.h"
#include "claw_frontend/parser/parser.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace claw::driver {
namespace {

namespace fs = std::filesystem;
using namespace claw::driver::driver_detail;

// ---------------------------------------------------------------------------
// Safety shell: parse-validate everything before writing anything.
// ---------------------------------------------------------------------------

// Returns the parse diagnostics for `source`, empty when it parses.
std::vector<claw::frontend::Diagnostic> parseDiagnostics(
    const fs::path& path, const std::string& source) {
    try {
        claw::frontend::Lexer lexer(source);
        claw::frontend::Parser parser(lexer.tokenize());
        parser.parseFile();
        return {};
    } catch (const claw::frontend::DiagnosticError& error) {
        return attachPath(error.diagnostics(), path);
    }
}

bool isHiddenName(const fs::path& path) {
    const std::string name = path.filename().string();
    return name.size() > 1 && name.front() == '.';
}

// One file fmt may write: display path for diagnostics, and
// on POSIX the pinned parent folder + entry name it was
// collected/read through, plus the identity captured when
// its content was read. Publish requires exactly that
// identity, so a different regular file swapped onto the
// name after reading -- a sentinel moved there -- is
// refused instead of overwritten with the formatted text
// of the file that was read (integration batch 32).
struct FmtFile {
    fs::path path;
    bool explicitFile = false;
#if defined(CLAW_DRIVER_FS_POSIX)
    fs_detail::Fd parentFd;
    std::string name;
    fs_detail::FileIdentity identity;
    bool identityKnown = false;
#endif
};

// Project traversal never enters build output (`target/`, `build/`)
// or hidden directories, and never follows symlinks: formatting a
// project must not rewrite generated or vendored trees. A path the
// user names explicitly is always honored as given. On POSIX the
// traversal itself is fd-relative (openDirAt O_NOFOLLOW per
// folder, entries judged AT_SYMLINK_NOFOLLOW), so a folder
// swapped for a symlink mid-traversal is refused/skipped
// instead of descended into outside the tree, and each file
// keeps its pinned parent for the read and the publish.
#if defined(CLAW_DRIVER_FS_POSIX)
bool collectProjectFilesAt(int dirFd, const fs::path& displayDir,
                           std::vector<FmtFile>& files,
                           std::string& error) {
    using namespace fs_detail;
    int err = 0;
    Fd dup = dupFd(dirFd, err);
    if (!dup) {
        error = "claw fmt: cannot read folder: " + displayDir.string() +
                "\n";
        return false;
    }
    DIR* stream = ::fdopendir(dup.release());
    if (stream == nullptr) {
        error = "claw fmt: cannot read folder: " + displayDir.string() +
                "\n";
        return false;
    }
    std::vector<std::string> names;
    errno = 0;
    while (const dirent* entry = ::readdir(stream)) {
        const std::string name = entry->d_name;
        if (name != "." && name != "..") {
            names.push_back(name);
        }
    }
    const int readErr = errno;
    ::closedir(stream);
    if (readErr != 0) {
        error = "claw fmt: cannot read folder: " + displayDir.string() +
                "\n";
        return false;
    }
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        const fs::path path = displayDir / name;
        struct stat st {};
        if (!statAtNoFollow(dirFd, name.c_str(), st, err)) {
            if (err == ENOENT) {
                continue; // vanished during traversal
            }
            error = "claw fmt: cannot read folder: " +
                    displayDir.string() + "\n";
            return false;
        }
        if (S_ISDIR(st.st_mode)) {
            if (name == "target" || name == "build" ||
                isHiddenName(path)) {
                continue;
            }
            Fd child = openDirAt(dirFd, name.c_str(), err);
            if (!child) {
                // Swapped for a symlink/non-folder after the
                // stat, or unreadable: an honest error, never
                // a silent skip or a descent outside.
                error = "claw fmt: cannot read folder: " +
                        path.string() + "\n";
                return false;
            }
            FileIdentity opened;
            if (!identityOfFd(child.get(), opened, err) ||
                opened != identityOfStat(st)) {
                error = "claw fmt: folder changed during "
                        "formatting: " +
                        path.string() + "\n";
                return false;
            }
            if (!collectProjectFilesAt(child.get(), path, files,
                                       error)) {
                return false;
            }
            continue;
        }
        if (S_ISREG(st.st_mode) && path.extension() == ".cat" &&
            !isHiddenName(path)) {
            FmtFile file;
            file.path = path;
            file.parentFd = dupFd(dirFd, err);
            if (!file.parentFd) {
                error = "claw fmt: cannot read folder: " +
                        displayDir.string() + "\n";
                return false;
            }
            file.name = name;
            files.push_back(std::move(file));
        }
        // Symlinks and other non-regular entries inside the
        // tree are skipped, exactly as collected before.
    }
    return true;
}

bool collectProjectFiles(const fs::path& root,
                         std::vector<FmtFile>& files,
                         std::string& error) {
    std::error_code ec;
    const auto canonical = fs::canonical(root, ec);
    int err = 0;
    fs_detail::Fd rootFd =
        ec ? fs_detail::Fd{}
           : fs_detail::openDirPathComponents(canonical, err);
    if (!rootFd) {
        error = "claw fmt: cannot read folder: " + root.string() + "\n";
        return false;
    }
    if (!collectProjectFilesAt(rootFd.get(), root, files, error)) {
        return false;
    }
    std::sort(files.begin(), files.end(),
              [](const FmtFile& a, const FmtFile& b) {
                  return a.path < b.path;
              });
    return true;
}
#else
bool collectProjectFiles(const fs::path& root, std::vector<FmtFile>& files,
                         std::string& error) {
    std::error_code ec;
    fs::recursive_directory_iterator it(root, ec);
    if (ec) {
        error = "claw fmt: cannot read folder: " + root.string() + ": " +
                ec.message() + "\n";
        return false;
    }
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            error = "claw fmt: cannot read folder: " + root.string() +
                    ": " + ec.message() + "\n";
            return false;
        }
        const fs::path path = it->path();
        std::error_code entryEc;
        if (it->is_directory(entryEc)) {
            const std::string name = path.filename().string();
            if (name == "target" || name == "build" ||
                isHiddenName(path) || it->is_symlink(entryEc)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (it->is_regular_file(entryEc) && !it->is_symlink(entryEc) &&
            path.extension() == ".cat" && !isHiddenName(path)) {
            FmtFile file;
            file.path = path;
            files.push_back(std::move(file));
        }
    }
    std::sort(files.begin(), files.end(),
              [](const FmtFile& a, const FmtFile& b) {
                  return a.path < b.path;
              });
    return true;
}
#endif

// Read one collected file, capturing its identity on POSIX.
// Traversal files are opened O_NOFOLLOW inside their pinned
// parent (a symlink swapped in after collection fails
// instead of being read through); an explicitly named file
// is opened as given, following a symlink the user named,
// and its target identity is captured for publish.
bool readFmtFile(FmtFile& file, std::string& content) {
#if defined(CLAW_DRIVER_FS_POSIX)
    using namespace fs_detail;
    int err = 0;
    Fd fd;
    if (file.explicitFile) {
        const int raw = ::open(file.path.c_str(),
                               O_RDONLY | O_CLOEXEC);
        if (raw < 0) {
            return false;
        }
        fd = Fd(raw);
    } else {
        fd = openFileAtNoFollow(file.parentFd.get(),
                                file.name.c_str(), err);
        if (!fd) {
            return false;
        }
    }
    struct stat st {};
    if (::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }
    file.identity = identityOfStat(st);
    file.identityKnown = true;
    content.clear();
    char buffer[8192];
    for (;;) {
        const ssize_t got = ::read(fd.get(), buffer, sizeof(buffer));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (got == 0) {
            break;
        }
        content.append(buffer, static_cast<size_t>(got));
    }
    return true;
#else
    std::ifstream in(file.path, std::ios::binary);
    if (!in) {
        return false;
    }
    content.assign(std::istreambuf_iterator<char>(in),
                   std::istreambuf_iterator<char>());
    return true;
#endif
}

// Writes via an O_EXCL staging file in the pinned parent
// folder + validate-and-exchange publish (driver_fs.h), so a
// failed write never leaves a half-formatted source, a
// planted symlink at the staging name is never written
// through, and a destination swapped after reading is judged
// again at publish time -- by identity, not merely by being
// a regular file. Contract (ratified design decision, 26 Dec 2026): an
// explicitly named symlink file is followed -- its target is
// formatted and the link preserved; an explicitly named
// symlink folder is followed to its real target by the
// traversal root. Symlinks found inside a traversed tree are
// skipped at collection and refused if swapped in before the
// write; their targets are never touched.
bool writeFileAtomically(FmtFile& file, const std::string& content,
                         std::string& error) {
    const fs::path& path = file.path;
    const bool explicitFile = file.explicitFile;
    std::error_code ec;
    fs::path publishPath = path;
    if (fs::is_symlink(path, ec)) {
        if (!explicitFile) {
            error = "claw fmt: refusing to write through symlink: " +
                    path.string() + "\n";
            return false;
        }
        const auto target = fs::canonical(path, ec);
        if (ec || !fs::is_regular_file(target, ec)) {
            error = "claw fmt: cannot write file: " + path.string() +
                    "\n";
            return false;
        }
        publishPath = target;
    }
#if defined(CLAW_DRIVER_FS_POSIX)
    using namespace claw::driver::fs_detail;
    Fd parentFd;
    std::string publishName;
    if (!explicitFile && file.parentFd) {
        int err = 0;
        parentFd = dupFd(file.parentFd.get(), err);
        publishName = file.name;
        if (!parentFd) {
            error = "claw fmt: cannot write file: " + path.string() +
                    "\n";
            return false;
        }
    } else {
        const fs::path parent =
            publishPath.has_parent_path() &&
                    !publishPath.parent_path().empty()
                ? publishPath.parent_path()
                : fs::path(".");
        const auto canonicalParent = fs::canonical(parent, ec);
        int err = 0;
        parentFd = ec ? Fd{}
                      : openDirPathComponents(canonicalParent, err);
        publishName = publishPath.filename().string();
        if (!parentFd) {
            error = "claw fmt: cannot write file: " + path.string() +
                    "\n";
            return false;
        }
    }
    int err = 0;
    std::string stagingName;
    Fd stagingFd = createStagingAt(parentFd.get(),
                                   "." + publishName, stagingName,
                                   err);
    if (!stagingFd) {
        error = "claw fmt: cannot write file: " + path.string() + "\n";
        return false;
    }
    FileIdentity stagingIdentity;
    if (!identityOfFd(stagingFd.get(), stagingIdentity, err)) {
        error = "claw fmt: cannot write file: " + path.string() + "\n";
        return false;
    }
    const auto removeStaging = [&]() {
        int ignored = 0;
        unlinkIfSameInodeAt(parentFd.get(), stagingName.c_str(),
                            stagingFd.get(), ignored);
    };
    if (!writeAll(stagingFd.get(), content, err)) {
        removeStaging();
        error = "claw fmt: cannot write file: " + path.string() + "\n";
        return false;
    }
    // Carry the destination's permission bits onto staging,
    // only from the exact file that was read.
    {
        Fd prior = openFileAtNoFollow(parentFd.get(),
                                      publishName.c_str(), err);
        struct stat st {};
        if (prior && ::fstat(prior.get(), &st) == 0 &&
            S_ISREG(st.st_mode) &&
            (!file.identityKnown ||
             identityOfStat(st) == file.identity)) {
            ::fchmod(stagingFd.get(), st.st_mode & 0777);
        }
    }
    const auto validate = [&file](int dirFd, const char* name,
                                  FileIdentity& validated,
                                  int& validateErr) -> int {
        struct stat st {};
        if (!statAtNoFollow(dirFd, name, st, validateErr)) {
            if (validateErr == ENOENT) {
                validateErr = 0;
                return 0;
            }
            return -1;
        }
        validateErr = 0;
        if (!S_ISREG(st.st_mode)) {
            return 0;
        }
        if (file.identityKnown &&
            identityOfStat(st) != file.identity) {
            return 0;
        }
        validated = identityOfStat(st);
        return 1;
    };
    bool refused = false;
    if (!publishStagingAt(parentFd.get(), stagingName.c_str(),
                          publishName.c_str(), stagingIdentity,
                          validate, err, refused)) {
        removeStaging();
        error = "claw fmt: cannot write file: " + path.string() +
                (refused ? " (it changed during formatting; nothing "
                           "was written through a symlink)\n"
                         : "\n");
        return false;
    }
    return true;
#else
    // Non-POSIX fallback: sibling temp + rename; an explicitly
    // named symlink is written through so the link is
    // preserved, a traversed symlink is refused above.
    if (publishPath != path) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << content;
        out.close();
        if (!out) {
            error = "claw fmt: cannot write file: " + path.string() +
                    "\n";
            return false;
        }
        return true;
    }
    const fs::path parent = path.has_parent_path() ? path.parent_path() : ".";
    const std::string unique = "tmp";
    fs::path temp;
    std::ofstream out;
    for (int attempt = 0; attempt < 100; ++attempt) {
        temp = parent / ("." + path.filename().string() + ".claw-fmt-" +
                         unique + "-" + std::to_string(attempt) + ".tmp");
        if (!fs::exists(temp, ec)) {
            out.open(temp, std::ios::binary | std::ios::trunc);
            if (out) {
                break;
            }
        }
    }
    if (!out) {
        error = "claw fmt: cannot write file: " + path.string() + "\n";
        return false;
    }
    out << content;
    out.close();
    if (!out) {
        fs::remove(temp, ec);
        error = "claw fmt: cannot write file: " + path.string() + "\n";
        return false;
    }
    const fs::perms permissions = fs::status(path, ec).permissions();
    if (!ec) {
        fs::permissions(temp, permissions, ec);
    }
    fs::rename(temp, path, ec);
    if (ec) {
        std::error_code removeEc;
        fs::remove(temp, removeEc);
        error = "claw fmt: cannot write file: " + path.string() + ": " +
                ec.message() + "\n";
        return false;
    }
    return true;
#endif
}

struct PendingFile {
    FmtFile file;
    std::string original;
    std::string formatted;
};

} // namespace

int runFmtCommand(int argc, char** argv) {
    bool checkOnly = false;
    bool targetSeen = false;
    fs::path target = ".";
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--check") {
            if (checkOnly) {
                std::cerr << cliErrorPrefix()
                          << "claw fmt: --check was given more than once.\n";
                printCommandHelp("fmt", true);
                return 1;
            }
            checkOnly = true;
        } else if (!arg.empty() && arg.front() == '-') {
            std::cerr << cliErrorPrefix() << "claw fmt: unknown option "
                      << arg << ".\n";
            printCommandHelp("fmt", true);
            return 1;
        } else if (targetSeen) {
            std::cerr << cliErrorPrefix()
                      << "claw fmt: unexpected extra argument '" << arg
                      << "'.\n";
            printCommandHelp("fmt", true);
            return 1;
        } else {
            targetSeen = true;
            target = arg;
        }
    }

    std::error_code ec;
    if (!fs::exists(target, ec)) {
        std::cerr << "claw fmt: path does not exist: " << target.string()
                  << "\n";
        return 1;
    }
    std::vector<FmtFile> files;
    if (fs::is_directory(target, ec)) {
        // An explicitly named symlink folder is followed to
        // its real target; symlinks inside the tree are
        // skipped by collectProjectFiles.
        std::string error;
        if (!collectProjectFiles(target, files, error)) {
            std::cerr << error;
            return 1;
        }
    } else if (fs::is_regular_file(target, ec)) {
        // An explicitly named file is formatted as given,
        // whatever its extension -- the same explicit-file
        // rule the project verbs use (integration batch 28: a source
        // named foo.ll builds as given). Folder traversal
        // above still collects .cat files only. Tightening
        // explicit files to .cat-only is a surface decision
        // for the author, not a folder-rule alignment.
        FmtFile file;
        file.path = target;
        file.explicitFile = true;
        files.push_back(std::move(file));
    } else {
        std::cerr << "claw fmt: path is not a regular file or folder: "
                  << target.string() << "\n";
        return 1;
    }

    // Read, parse-validate, and format everything first. If any file
    // is invalid, nothing is written: fmt never reports success on
    // unparseable source and never leaves a project half-formatted.
    std::vector<PendingFile> pending;
    bool failed = false;
    for (FmtFile& file : files) {
        std::string original;
        if (!readFmtFile(file, original)) {
            std::cerr << "claw fmt: cannot read file: "
                      << file.path.string()
                      << "\nclaw fmt: no files were changed.\n";
            return 1;
        }
        const auto diagnostics = parseDiagnostics(file.path, original);
        if (!diagnostics.empty()) {
            std::cerr << formatDiagnosticsWithSources(
                             diagnostics, file.path.string(), original)
                      << "\n";
            failed = true;
            continue;
        }
        std::string formatted = fmt_detail::formatSource(original);
        // Belt and braces: the formatted text must parse too, or the
        // formatter itself is buggy and the file stays untouched.
        if (!parseDiagnostics(file.path, formatted).empty()) {
            claw::frontend::Diagnostic diagnostic;
            diagnostic.stage = "parse";
            diagnostic.message =
                "claw fmt refused to write this file: formatting it "
                "would not produce valid Cat source, so it was left "
                "unchanged. This is a formatter bug; please report it.";
            diagnostic.path = file.path.string();
            std::cerr << formatDiagnosticsWithSources(
                             {diagnostic}, file.path.string(), original)
                      << "\n";
            failed = true;
            continue;
        }
        pending.push_back(PendingFile{std::move(file), original,
                                      std::move(formatted)});
    }
    if (failed) {
        std::cerr << "claw fmt: no files were changed.\n";
        return 1;
    }

    int changed = 0;
    for (PendingFile& file : pending) {
        if (file.original == file.formatted) {
            continue;
        }
        ++changed;
        if (!checkOnly) {
            std::string error;
            if (!writeFileAtomically(file.file, file.formatted, error)) {
                std::cerr << error;
                return 1;
            }
        }
    }
    std::cout << (checkOnly ? "Would format " : "Formatted ") << changed
              << (changed == 1 ? " file\n" : " files\n");
    return (checkOnly && changed > 0) ? 1 : 0;
}

} // namespace claw::driver
