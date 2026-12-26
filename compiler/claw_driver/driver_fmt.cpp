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

// Project traversal never enters build output (`target/`, `build/`)
// or hidden directories, and never follows symlinks: formatting a
// project must not rewrite generated or vendored trees. A path the
// user names explicitly is always honored as given.
bool collectProjectFiles(const fs::path& root, std::vector<fs::path>& files,
                         std::string& error) {
    std::error_code ec;
    // No skip_permission_denied: an unreadable folder is an honest
    // error, never a silent skip that reports success.
    fs::recursive_directory_iterator it(root, ec);
    if (ec) {
        error = "claw fmt: cannot read folder: " + root.string() + ": " +
                ec.message() + "\n";
        return false;
    }
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            error = "claw fmt: cannot read folder: " + root.string() + ": " +
                    ec.message() + "\n";
            return false;
        }
        const fs::path path = it->path();
        std::error_code entryEc;
        if (it->is_directory(entryEc)) {
            const std::string name = path.filename().string();
            if (name == "target" || name == "build" || isHiddenName(path) ||
                it->is_symlink(entryEc)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (it->is_regular_file(entryEc) && !it->is_symlink(entryEc) &&
            path.extension() == ".cat" && !isHiddenName(path)) {
            files.push_back(path);
        }
    }
    std::sort(files.begin(), files.end());
    return true;
}

// Writes via an O_EXCL staging file in the pinned parent
// folder + validate-and-exchange publish (driver_fs.h), so a
// failed write never leaves a half-formatted source, a
// planted symlink at the staging name is never written
// through, and a destination swapped after reading is judged
// again at publish time. Contract (Setya, 26 Dec 2026): an
// explicitly named symlink file is followed -- its target is
// formatted and the link preserved; an explicitly named
// symlink folder is followed to its real target by the
// traversal root. Symlinks found inside a traversed tree are
// skipped at collection and refused if swapped in before the
// write; their targets are never touched.
bool writeFileAtomically(const fs::path& path, const std::string& content,
                         bool explicitFile, std::string& error) {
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
    const fs::path parent = publishPath.has_parent_path() &&
                                    !publishPath.parent_path().empty()
                                ? publishPath.parent_path()
                                : fs::path(".");
    const auto canonicalParent = fs::canonical(parent, ec);
    int err = 0;
    Fd parentFd = ec ? Fd{} : openDirPathComponents(canonicalParent, err);
    if (!parentFd) {
        error = "claw fmt: cannot write file: " + path.string() + "\n";
        return false;
    }
    std::string stagingName;
    Fd stagingFd = createStagingAt(
        parentFd.get(), "." + publishPath.filename().string(),
        stagingName, err);
    if (!stagingFd) {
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
    // Carry the destination's permission bits onto staging.
    {
        Fd prior = openFileAtNoFollow(
            parentFd.get(), publishPath.filename().string().c_str(), err);
        struct stat st {};
        if (prior && ::fstat(prior.get(), &st) == 0 &&
            S_ISREG(st.st_mode)) {
            ::fchmod(stagingFd.get(), st.st_mode & 0777);
        }
    }
    const auto validate = [](int dirFd, const char* name,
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
        return S_ISREG(st.st_mode) ? 1 : 0;
    };
    bool refused = false;
    if (!publishStagingAt(parentFd.get(), stagingName.c_str(),
                          publishPath.filename().string().c_str(),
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
            error = "claw fmt: cannot write file: " + path.string() + "\n";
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
    fs::path path;
    std::string original;
    std::string formatted;
    bool explicitFile = false;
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
    std::vector<fs::path> files;
    bool explicitFile = false;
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
        // rule the project verbs use (integrasi28: a source
        // named foo.ll builds as given). Folder traversal
        // above still collects .cat files only. Tightening
        // explicit files to .cat-only is a surface decision
        // for Setya, not a folder-rule alignment.
        files.push_back(target);
        explicitFile = true;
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
    for (const fs::path& file : files) {
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            std::cerr << "claw fmt: cannot read file: " << file.string()
                      << "\nclaw fmt: no files were changed.\n";
            return 1;
        }
        const std::string original((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
        const auto diagnostics = parseDiagnostics(file, original);
        if (!diagnostics.empty()) {
            std::cerr << formatDiagnosticsWithSources(diagnostics,
                                                      file.string(), original)
                      << "\n";
            failed = true;
            continue;
        }
        std::string formatted = fmt_detail::formatSource(original);
        // Belt and braces: the formatted text must parse too, or the
        // formatter itself is buggy and the file stays untouched.
        if (!parseDiagnostics(file, formatted).empty()) {
            claw::frontend::Diagnostic diagnostic;
            diagnostic.stage = "parse";
            diagnostic.message =
                "claw fmt refused to write this file: formatting it "
                "would not produce valid Cat source, so it was left "
                "unchanged. This is a formatter bug; please report it.";
            diagnostic.path = file.string();
            std::cerr << formatDiagnosticsWithSources({diagnostic},
                                                      file.string(), original)
                      << "\n";
            failed = true;
            continue;
        }
        pending.push_back(PendingFile{file, original, std::move(formatted), explicitFile});
    }
    if (failed) {
        std::cerr << "claw fmt: no files were changed.\n";
        return 1;
    }

    int changed = 0;
    for (const PendingFile& file : pending) {
        if (file.original == file.formatted) {
            continue;
        }
        ++changed;
        if (!checkOnly) {
            std::string error;
            if (!writeFileAtomically(file.path, file.formatted, file.explicitFile, error)) {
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
