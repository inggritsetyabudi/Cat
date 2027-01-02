#include "claw_driver/driver_internal.h"

#include "claw_driver/driver_fs.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#if defined(CLAW_DRIVER_FS_POSIX)
#include <pwd.h>
#include <unistd.h>
#endif

// `claw clean`: remove exactly the documented artifact
// folders of one project root, fd-pinned on POSIX so a
// symlink swapped in after preflight cannot redirect the
// deletion outside the project (see driver_fs.h). Help text
// stays in driver_cli.cpp.
namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {
namespace {

namespace fs = std::filesystem;

bool isAncestorOf(const fs::path& ancestor, const fs::path& path) {
    auto ancestorIt = ancestor.begin();
    auto pathIt = path.begin();
    for (; ancestorIt != ancestor.end(); ++ancestorIt, ++pathIt) {
        if (pathIt == path.end() || *ancestorIt != *pathIt) {
            return false;
        }
    }
    return pathIt != path.end();
}

// One documented clean scope as path components under the
// project root; all but the last component are intermediates
// whose being a symlink (or a non-folder) would move or block
// the removal, so they refuse the whole clean in preflight.
struct CleanScope {
    std::vector<std::string> components;
};

fs::path cleanScopePath(const fs::path& root, const CleanScope& scope,
                        size_t count) {
    fs::path path = root;
    for (size_t i = 0; i < count; ++i) {
        path /= scope.components[i];
    }
    return path;
}

#if defined(CLAW_DRIVER_FS_POSIX)
// POSIX clean execution, fd-pinned against symlink swaps
// between preflight and removal (see driver_fs.h): the
// project root and every intermediate folder are pinned as
// open directory fds during preflight, and each artifact is
// removed relative to its pinned parent with O_NOFOLLOW
// semantics, so a target/ swapped for a symlink after
// preflight cannot redirect the deletion outside the project,
// and an artifact swapped for a symlink loses only the link.
int executeCleanPosix(const fs::path& root,
                      const std::vector<CleanScope>& scopes,
                      const std::string& scopeText) {
    using namespace fs_detail;
    int err = 0;
    Fd rootFd = openDirPathComponents(root, err);
    if (!rootFd) {
        std::cerr << "claw clean: cannot open project folder '"
                  << root.string() << "': " << std::strerror(err)
                  << "; nothing was removed.\n";
        return 1;
    }
    // Re-verify the manifest inside the pinned root: the path
    // check that admitted this root could have raced a swap.
    // A symlinked claw.toml still counts as the marker (it
    // cannot expand the fixed removal scope); anything else
    // missing or non-regular means this is no longer the
    // project folder that was checked.
    struct stat manifestStat {};
    if (!statAtNoFollow(rootFd.get(), "claw.toml", manifestStat, err) ||
        !(S_ISREG(manifestStat.st_mode) ||
          (S_ISLNK(manifestStat.st_mode) &&
           fs::is_regular_file(root / "claw.toml")))) {
        std::cerr << "claw clean: '" << root.string()
                  << "' is not a Claw project folder (no claw.toml), so "
                     "nothing was removed. Hint: run `claw clean` inside "
                     "a project folder or pass its path; `claw init "
                     "<folder>` creates a project.\n";
        return 1;
    }

    struct PlannedRemoval {
        Fd parent;
        std::string name;
        fs::path display;
        bool linkOnly;
        // Identity judged in preflight: only that exact
        // entry may be removed. A regular sentinel swapped
        // onto a preflighted symlink name (linkOnly) or a
        // different folder swapped onto an artifact name is
        // refused instead of deleted (integration batch 32).
        FileIdentity identity;
    };
    std::vector<PlannedRemoval> plan;
    for (const auto& scope : scopes) {
        const fs::path artifact =
            cleanScopePath(root, scope, scope.components.size());
        Fd parent = dupFd(rootFd.get(), err);
        if (!parent) {
            std::cerr << "claw clean: cannot pin project folder '"
                      << root.string() << "': " << std::strerror(err)
                      << "; nothing was removed.\n";
            return 1;
        }
        bool missing = false;
        for (size_t i = 0; i + 1 < scope.components.size(); ++i) {
            const fs::path intermediate =
                cleanScopePath(root, scope, i + 1);
            struct stat st {};
            if (!statAtNoFollow(parent.get(),
                                scope.components[i].c_str(), st, err)) {
                if (err == ENOENT) {
                    missing = true;
                    break;
                }
                std::cerr << "claw clean: cannot inspect '"
                          << intermediate.string()
                          << "': " << std::strerror(err)
                          << "; nothing was removed.\n";
                return 1;
            }
            if (S_ISLNK(st.st_mode)) {
                std::cerr << "claw clean: '" << intermediate.string()
                          << "' is a symlink, so removing '"
                          << artifact.string()
                          << "' would delete outside the project folder; "
                             "nothing was removed. Hint: replace the "
                             "symlink with a real folder inside the "
                             "project, or remove the stale link "
                             "yourself.\n";
                return 1;
            }
            if (!S_ISDIR(st.st_mode)) {
                std::cerr << "claw clean: '" << intermediate.string()
                          << "' exists but is not a folder, so '"
                          << artifact.string()
                          << "' cannot be a build artifact folder; "
                             "nothing was removed. Hint: move that "
                             "file aside yourself if this path should "
                             "hold build artifacts.\n";
                return 1;
            }
            Fd next = openDirAt(parent.get(),
                                scope.components[i].c_str(), err);
            if (!next) {
                std::cerr << "claw clean: '" << intermediate.string()
                          << "' changed while clean was checking it ("
                          << std::strerror(err)
                          << "), so nothing was removed. Hint: make "
                             "sure no other process is swapping "
                             "folders inside the project, then run "
                             "`claw clean` again.\n";
                return 1;
            }
            parent = std::move(next);
        }
        if (missing) {
            continue;
        }
        struct stat st {};
        if (!statAtNoFollow(parent.get(), scope.components.back().c_str(),
                            st, err)) {
            if (err == ENOENT) {
                continue;
            }
            std::cerr << "claw clean: cannot inspect '" << artifact.string()
                      << "': " << std::strerror(err)
                      << "; nothing was removed.\n";
            return 1;
        }
        if (S_ISLNK(st.st_mode)) {
            plan.push_back(PlannedRemoval{std::move(parent),
                                          scope.components.back(),
                                          artifact, true,
                                          identityOfStat(st)});
        } else if (S_ISDIR(st.st_mode)) {
            plan.push_back(PlannedRemoval{std::move(parent),
                                          scope.components.back(),
                                          artifact, false,
                                          identityOfStat(st)});
        } else {
            std::cerr << "claw clean: '" << artifact.string()
                      << "' exists but is not a folder, so it is not a "
                         "build artifact folder; nothing was removed. "
                         "Hint: move that file aside yourself if this "
                         "path should hold build artifacts.\n";
            return 1;
        }
    }

    if (plan.empty()) {
        std::cout << "Nothing to clean in " << root.string() << ": no "
                  << scopeText << " to remove.\n";
        return 0;
    }
    size_t totalEntries = 0;
    for (auto& removal : plan) {
        size_t removed = 0;
        bool ok = false;
        if (removal.linkOnly) {
            FileIdentity current;
            if (!identityAt(removal.parent.get(),
                            removal.name.c_str(), current, err)) {
                ok = false;
            } else if (!current.present) {
                ok = true; // already gone; the goal state holds
            } else if (current != removal.identity) {
                err = ESTALE;
                ok = false;
            } else {
                ok = unlinkAt(removal.parent.get(),
                              removal.name.c_str(), false, err);
                if (ok) {
                    removed = 1;
                } else if (err == ENOENT) {
                    ok = true;
                }
            }
        } else {
            ok = removeTreeAt(removal.parent.get(),
                              removal.name.c_str(), removed, err,
                              /*requireDirectory=*/true, 0,
                              &removal.identity);
        }
        if (!ok) {
            std::cerr << "claw clean: failed to remove '"
                      << removal.display.string()
                      << "': "
                      << (err == ESTALE
                              ? "it changed during clean (a "
                                "different file is there now), so "
                                "it was left in place"
                              : std::strerror(err))
                      << ". Entries already reported above were "
                         "removed; nothing outside the project folder "
                         "was touched.\n";
            return 1;
        }
        totalEntries += removed;
        std::cout << "Removed " << removal.display.string() << " ("
                  << removed << (removed == 1 ? " entry" : " entries")
                  << ")\n";
    }
    std::cout << "Cleaned " << root.string() << ": " << plan.size()
              << (plan.size() == 1 ? " artifact path, "
                                   : " artifact paths, ")
              << totalEntries
              << (totalEntries == 1 ? " entry" : " entries")
              << " removed.\n";
    return 0;
}
#else
// Non-POSIX clean execution: the same preflight refusals and
// scopes, path-based. Windows has no native backend and this
// path is not live-proven or symlink-swap hardened; the
// fd-pinned execution above is the proven GNU/Linux form.
int executeCleanPathBased(const fs::path& root,
                          const std::vector<CleanScope>& scopes,
                          const std::string& scopeText) {
    struct PlannedRemoval {
        fs::path path;
        bool linkOnly;
    };
    std::vector<PlannedRemoval> plan;
    for (const auto& scope : scopes) {
        const fs::path artifact =
            cleanScopePath(root, scope, scope.components.size());
        bool missing = false;
        for (size_t i = 0; i + 1 < scope.components.size(); ++i) {
            const fs::path intermediate =
                cleanScopePath(root, scope, i + 1);
            std::error_code statusEc;
            const auto status = fs::symlink_status(intermediate, statusEc);
            if (statusEc || !fs::exists(status)) {
                missing = true;
                break;
            }
            if (fs::is_symlink(status)) {
                std::cerr << "claw clean: '" << intermediate.string()
                          << "' is a symlink, so removing '"
                          << artifact.string()
                          << "' would delete outside the project folder; "
                             "nothing was removed. Hint: replace the "
                             "symlink with a real folder inside the "
                             "project, or remove the stale link "
                             "yourself.\n";
                return 1;
            }
            if (!fs::is_directory(status)) {
                std::cerr << "claw clean: '" << intermediate.string()
                          << "' exists but is not a folder, so '"
                          << artifact.string()
                          << "' cannot be a build artifact folder; "
                             "nothing was removed. Hint: move that "
                             "file aside yourself if this path should "
                             "hold build artifacts.\n";
                return 1;
            }
        }
        if (missing) {
            continue;
        }
        std::error_code statusEc;
        const auto status = fs::symlink_status(artifact, statusEc);
        if (statusEc || !fs::exists(status)) {
            continue;
        }
        if (fs::is_symlink(status)) {
            plan.push_back({artifact, true});
        } else if (fs::is_directory(status)) {
            plan.push_back({artifact, false});
        } else {
            std::cerr << "claw clean: '" << artifact.string()
                      << "' exists but is not a folder, so it is not a "
                         "build artifact folder; nothing was removed. "
                         "Hint: move that file aside yourself if this "
                         "path should hold build artifacts.\n";
            return 1;
        }
    }
    if (plan.empty()) {
        std::cout << "Nothing to clean in " << root.string() << ": no "
                  << scopeText << " to remove.\n";
        return 0;
    }
    size_t totalEntries = 0;
    for (const auto& removal : plan) {
        std::error_code removeEc;
        const size_t removed = removal.linkOnly
            ? (fs::remove(removal.path, removeEc) ? 1 : 0)
            : fs::remove_all(removal.path, removeEc);
        if (removeEc) {
            std::cerr << "claw clean: failed to remove '"
                      << removal.path.string() << "': "
                      << removeEc.message() << "\n";
            return 1;
        }
        totalEntries += removed;
        std::cout << "Removed " << removal.path.string() << " (" << removed
                  << (removed == 1 ? " entry" : " entries") << ")\n";
    }
    std::cout << "Cleaned " << root.string() << ": " << plan.size()
              << (plan.size() == 1 ? " artifact path, "
                                   : " artifact paths, ")
              << totalEntries
              << (totalEntries == 1 ? " entry" : " entries")
              << " removed.\n";
    return 0;
}
#endif

} // namespace

// `claw clean [--cache | --all] [path]`: remove exactly the
// documented artifact folders of one Claw project, and nothing
// else. The root must be a project folder (it contains
// claw.toml): a regular file is never silently promoted to its
// parent folder, a symlink root is resolved first and judged by
// its real target, and the filesystem root, the home folder, and
// any folder containing the home folder are refused even if a
// stray claw.toml sits there. Every in-scope path is preflighted
// before anything is removed: an artifact path that is a symlink
// loses only the link, a symlinked intermediate folder (target/
// or target/build/) would resolve the removal outside the
// project and refuses the whole clean, and a non-directory at an
// artifact path is not an artifact folder and also refuses.
int runCleanCommand(int argc, char** argv) {
    std::string mode = "default";
    bool modeSeen = false;
    bool targetSeen = false;
    fs::path target = ".";
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--cache" || arg == "--all") {
            if (modeSeen) {
                std::cerr << cliErrorPrefix()
                          << "claw clean: give only one of --cache or --all.\n";
                printCommandHelp("clean", true);
                return 1;
            }
            modeSeen = true;
            mode = arg;
        } else if (!arg.empty() && arg.front() == '-') {
            std::cerr << cliErrorPrefix() << "claw clean: unknown option "
                      << arg << ".\n";
            printCommandHelp("clean", true);
            return 1;
        } else if (targetSeen) {
            std::cerr << cliErrorPrefix()
                      << "claw clean: unexpected extra argument '" << arg
                      << "'.\n";
            printCommandHelp("clean", true);
            return 1;
        } else {
            targetSeen = true;
            target = arg;
        }
    }

    std::error_code ec;
    const auto targetStatus = fs::symlink_status(target, ec);
    if (ec || !fs::exists(targetStatus)) {
        std::cerr << "claw clean: path does not exist: " << target.string() << "\n";
        return 1;
    }
    if (!fs::is_directory(target)) {
        if (fs::is_symlink(targetStatus)) {
            std::cerr << "claw clean: '" << target.string()
                      << "' is a symlink that does not resolve to a folder, so nothing was removed. "
                         "Hint: pass the project folder itself (the folder containing claw.toml).\n";
        } else {
            std::cerr << "claw clean: '" << target.string()
                      << "' is not a folder; clean removes artifacts from a project folder, "
                         "never from a file's parent folder, so nothing was removed. "
                         "Hint: pass the folder that contains claw.toml, for example `claw clean .` inside the project.\n";
        }
        return 1;
    }
    const fs::path root = fs::canonical(target, ec);
    if (ec) {
        std::cerr << "claw clean: cannot resolve path: " << target.string()
                  << ": " << ec.message() << "\n";
        return 1;
    }
    if (root == root.root_path()) {
        std::cerr << "claw clean: refusing to clean the filesystem root '" << root.string()
                  << "'; nothing was removed. Hint: pass a project folder.\n";
        return 1;
    }
    // Home guard boundary: HOME/USERPROFILE are the caller's
    // own environment, so this guard is a convenience against
    // cleaning the wrong folder, never a security boundary
    // against the caller -- a spoofed HOME can only make
    // clean refuse a project it would otherwise clean. What
    // it must not do is silently switch off: a bogus or
    // unset HOME used to skip the guard entirely, so on
    // POSIX the passwd entry for the real uid is unioned in
    // as a second protected home that the environment
    // cannot talk away. (The claw.toml requirement and the
    // fixed target/build scopes bound the damage either
    // way; nothing outside those folders is ever removed.)
    std::vector<fs::path> protectedHomes;
    const auto addProtectedHome = [&](const fs::path& value) {
        if (value.empty()) {
            return;
        }
        std::error_code homeEc;
        const fs::path home = fs::canonical(value, homeEc);
        if (!homeEc) {
            protectedHomes.push_back(home);
        }
    };
    const auto envHome = [](const char* name) {
#if defined(_WIN32)
        // Wide environment: a non-ASCII profile folder must
        // stay protected, not decode to a folder that does
        // not exist and silently switch the guard off.
        const std::wstring wideName(name, name + std::strlen(name));
        const wchar_t* value = _wgetenv(wideName.c_str());
        return value == nullptr ? fs::path{}
                                : fs::path(value);
#else
        const char* value = std::getenv(name);
        if (value == nullptr) return fs::path{};
        const std::string text(value);
        return fs::path(std::u8string(text.begin(), text.end()));
#endif
    };
    addProtectedHome(envHome("HOME"));
    addProtectedHome(envHome("USERPROFILE"));
#if defined(CLAW_DRIVER_FS_POSIX)
    if (const passwd* entry = ::getpwuid(::getuid());
        entry != nullptr) {
        addProtectedHome(fs::path(entry->pw_dir));
    }
#endif
    for (const fs::path& home : protectedHomes) {
        if (root == home || isAncestorOf(root, home)) {
            std::cerr << "claw clean: refusing to clean '" << root.string()
                      << "' because it is your home folder or contains it; nothing was removed. "
                         "Hint: pass the project folder inside it.\n";
            return 1;
        }
    }
    if (!fs::is_regular_file(root / "claw.toml")) {
        std::cerr << "claw clean: '" << root.string()
                  << "' is not a Claw project folder (no claw.toml), so nothing was removed. ";
        // A project subfolder is refused like any non-root
        // folder, but the tutor names the root it belongs to.
        fs::path ancestor = root.parent_path();
        bool namedAncestor = false;
        while (!ancestor.empty()) {
            if (fs::is_regular_file(ancestor / "claw.toml")) {
                std::cerr << "Hint: it is inside the project at '"
                          << ancestor.string()
                          << "'; clean the project root instead: "
                             "`claw clean '"
                          << ancestor.string() << "'`.\n";
                namedAncestor = true;
                break;
            }
            if (ancestor == ancestor.root_path()) {
                break;
            }
            ancestor = ancestor.parent_path();
        }
        if (!namedAncestor) {
            std::cerr << "Hint: run `claw clean` inside a project folder or pass its path; "
                         "`claw init <folder>` creates a project.\n";
        }
        return 1;
    }

    // The documented scopes, as components under the root.
    std::vector<CleanScope> scopes;
    std::string scopeText;
    if (mode == "--cache") {
        // The real cache (integrasi63 stage 3): the
        // whole-program object cache and the fingerprint
        // records that prove it, plus the legacy
        // target/build/cache/ folder older builds created.
        // Executables under target/debug|release/ are kept;
        // the next build redoes codegen and repopulates.
        scopes.push_back(CleanScope{{"target", "build", "cache"}});
        scopes.push_back(CleanScope{{"target", "build", "objects"}});
        scopes.push_back(
            CleanScope{{"target", "build", "fingerprints"}});
        scopeText = "target/build/cache, target/build/objects, "
                    "or target/build/fingerprints";
    } else if (mode == "--all") {
        scopes.push_back(CleanScope{{"target"}});
        scopes.push_back(CleanScope{{"build"}});
        scopeText = "target or build";
    } else {
        scopes.push_back(CleanScope{{"target", "debug"}});
        scopes.push_back(CleanScope{{"target", "release"}});
        scopes.push_back(CleanScope{{"build"}});
        scopeText = "target/debug, target/release, or build";
    }
#if defined(CLAW_DRIVER_FS_POSIX)
    return executeCleanPosix(root, scopes, scopeText);
#else
    return executeCleanPathBased(root, scopes, scopeText);
#endif
}

} // namespace driver_detail

} // namespace claw::driver
