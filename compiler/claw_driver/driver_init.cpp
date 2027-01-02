#include "claw_driver/driver_internal.h"

#include "claw_driver/driver_fs.h"
#include "claw_frontend/compat/compat.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#elif !defined(CLAW_DRIVER_FS_POSIX)
#include <fcntl.h>
#include <unistd.h>
#endif
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// `claw init`: create claw.toml + root main.cat, all-or-
// nothing, fd-pinned on POSIX so a symlink swapped in after
// preflight is never written through (see driver_fs.h).
// Help text stays in driver_cli.cpp.
namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {
namespace {

namespace fs = std::filesystem;

// True when `path` itself exists, including as a dangling symlink
// (fs::exists follows the link and reports a dangling link as
// missing, which is exactly the case init/clean must not write or
// delete through).
bool lexists(const fs::path& path) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    return !ec && fs::exists(status);
}

// Exact refusal for an init path that exists but is not a
// folder. A dangling symlink is named as what it is -- a
// link whose target does not exist (through a whole chain),
// never flattened into "already exists and is not a folder"
// (integration batch 31) -- and a symlink loop is named as a loop. An
// explicitly named symlink to a real folder is followed by
// the caller and never reaches here.
std::string nonFolderRefusal(const fs::path& path) {
    std::error_code ec;
    fs::path current = fs::absolute(path, ec).lexically_normal();
    if (ec) {
        current = path;
    }
    std::vector<fs::path> visited;
    for (int hop = 0;; ++hop) {
        ec.clear();
        const auto status = fs::symlink_status(current, ec);
        if (ec || status.type() == fs::file_type::not_found) {
            return "claw init: '" + path.string() +
                   "' is a symlink to '" + current.string() +
                   "', which does not exist; nothing was created. "
                   "Hint: create that target folder first, or "
                   "remove the symlink and run `claw init` again.\n";
        }
        if (status.type() != fs::file_type::symlink) {
            if (hop == 0) {
                return "claw init: '" + path.string() +
                       "' already exists and is not a folder; "
                       "nothing was created. Hint: pass a new "
                       "folder name or an existing folder.\n";
            }
            return "claw init: '" + path.string() +
                   "' is a symlink to '" + current.string() +
                   "', which is not a folder; nothing was "
                   "created. Hint: pass a new folder name or an "
                   "existing folder.\n";
        }
        if (std::find(visited.begin(), visited.end(), current) !=
            visited.end()) {
            return "claw init: '" + path.string() +
                   "' is a symlink loop (following it never "
                   "reaches a folder); nothing was created. "
                   "Hint: remove the loop, then run `claw init` "
                   "again.\n";
        }
        if (hop >= 40) {
            return "claw init: '" + path.string() +
                   "' is a symlink chain longer than 40 hops; "
                   "nothing was created. Hint: shorten the "
                   "chain, then run `claw init` again.\n";
        }
        visited.push_back(current);
        ec.clear();
        const fs::path target = fs::read_symlink(current, ec);
        if (ec) {
            return "claw init: '" + path.string() +
                   "' is a symlink that cannot be resolved (" +
                   ec.message() +
                   "); nothing was created. Hint: pass a new "
                   "folder name or an existing folder.\n";
        }
        const fs::path next = target.is_absolute()
                                  ? target
                                  : current.parent_path() / target;
        ec.clear();
        current = fs::weakly_canonical(next, ec);
        if (ec) {
            current = next.lexically_normal();
        }
    }
}

// Strict UTF-8: no overlong forms, no surrogates, nothing above
// U+10FFFF. A project name that is not UTF-8 cannot be written
// into claw.toml (TOML documents are UTF-8), so init rejects it
// before creating anything instead of emitting an invalid file.
bool isValidUtf8(std::string_view text) {
    size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80) {
            ++i;
            continue;
        }
        size_t length = 0;
        char32_t value = 0;
        char32_t minimum = 0;
        if ((lead & 0xE0) == 0xC0) {
            length = 2;
            value = lead & 0x1F;
            minimum = 0x80;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            value = lead & 0x0F;
            minimum = 0x800;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            value = lead & 0x07;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (i + length > text.size()) {
            return false;
        }
        for (size_t j = 1; j < length; ++j) {
            const auto continuation =
                static_cast<unsigned char>(text[i + j]);
            if ((continuation & 0xC0) != 0x80) {
                return false;
            }
            value = static_cast<char32_t>((value << 6) |
                                          (continuation & 0x3F));
        }
        if (value < minimum || value > 0x10FFFF ||
            (value >= 0xD800 && value <= 0xDFFF)) {
            return false;
        }
        i += length;
    }
    return true;
}

// Escape a folder name as a TOML basic string body, so a folder
// named `bad"name` or `bad\name` still produces a claw.toml that
// parses back to exactly that name. Spaces and non-ASCII UTF-8
// stay literal; only the characters TOML requires escaped are.
std::string escapeTomlBasicString(std::string_view text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\t': out += "\\t"; break;
        case '\n': out += "\\n"; break;
        case '\f': out += "\\f"; break;
        case '\r': out += "\\r"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20 || c == '\x7f') {
                out += "\\u00";
                out += kHex[(static_cast<unsigned char>(c) >> 4) & 0xF];
                out += kHex[static_cast<unsigned char>(c) & 0xF];
            } else {
                out += c;
            }
            break;
        }
    }
    return out;
}

#if !defined(CLAW_DRIVER_FS_POSIX)
// Create-new only, never truncate: a file or symlink planted
// at the name after preflight fails the create instead of
// being written through (the POSIX path gets this from
// O_CREAT|O_EXCL|O_NOFOLLOW inside the pinned folder).
// `created` reports whether this call created the file, so
// rollback removes only our own file, never a sentinel that
// was already there.
bool writeNewFile(const fs::path& path, const std::string& content,
                  bool& created) {
    created = false;
#if defined(_WIN32)
    const int descriptor = _wopen(path.wstring().c_str(),
                                  _O_WRONLY | _O_CREAT | _O_EXCL |
                                      _O_BINARY,
                                  _S_IREAD | _S_IWRITE);
#else
    const int descriptor =
        ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
#endif
    if (descriptor < 0) {
        return false;
    }
    created = true;
    size_t done = 0;
    while (done < content.size()) {
#if defined(_WIN32)
        const int written = _write(
            descriptor, content.data() + done,
            static_cast<unsigned>(content.size() - done));
#else
        const ssize_t written =
            ::write(descriptor, content.data() + done,
                    content.size() - done);
#endif
        if (written <= 0) {
#if defined(_WIN32)
            _close(descriptor);
#else
            ::close(descriptor);
#endif
            return false;
        }
        done += static_cast<size_t>(written);
    }
#if defined(_WIN32)
    return _close(descriptor) == 0;
#else
    return ::close(descriptor) == 0;
#endif
}
#endif

#if defined(CLAW_DRIVER_FS_POSIX)
// POSIX init execution, fd-pinned against symlink swaps
// between preflight and writing (see driver_fs.h): the
// existing ancestor is canonicalized and pinned component by
// component, missing folders are created with mkdirat and
// pinned with openat(O_NOFOLLOW), and main.cat/claw.toml are
// created O_CREAT|O_EXCL|O_NOFOLLOW inside the pinned folder,
// so a symlink planted at any point after preflight is never
// written through and creation stays in the real folder even
// if its path is swapped afterwards. main.cat is still
// written before claw.toml (manifest = commit marker), an
// existing regular main.cat is kept, and folders init created
// are rolled back (deepest first, only while empty) on
// failure.
int executeInitPosix(const fs::path& dir, const fs::path& absoluteDir,
                     const std::string& name, const fs::path& manifest,
                     const fs::path& entry) {
    using namespace fs_detail;
    struct CreatedDir {
        Fd parent;
        std::string name;
        FileIdentity identity;
    };
    std::vector<CreatedDir> created;
    const auto rollbackDirs = [&created]() {
        for (auto it = created.rbegin(); it != created.rend(); ++it) {
            // Remove only the exact folder init created: a
            // different (empty) folder swapped onto the name
            // is not ours to rmdir (integration batch 32).
            int err = 0;
            FileIdentity current;
            if (identityAt(it->parent.get(), it->name.c_str(),
                           current, err) &&
                current.present && current == it->identity) {
                int ignored = 0;
                unlinkAt(it->parent.get(), it->name.c_str(), true,
                         ignored);
            }
        }
    };

    // Nearest existing ancestor; the components below it are
    // the folders init may have to create.
    fs::path existing = absoluteDir;
    std::vector<std::string> missing; // deepest first
    while (!lexists(existing)) {
        missing.push_back(existing.filename().string());
        existing = existing.parent_path();
    }
    std::error_code ec;
    if (!fs::is_directory(existing, ec)) {
        std::cerr << nonFolderRefusal(existing);
        return 1;
    }
    const fs::path canonicalExisting = fs::canonical(existing, ec);
    if (ec) {
        std::cerr << "claw init: cannot resolve project folder: "
                  << dir.string() << "\n";
        return 1;
    }
    int err = 0;
    Fd dirFd = openDirPathComponents(canonicalExisting, err);
    if (!dirFd) {
        std::cerr << "claw init: cannot open project folder '"
                  << canonicalExisting.string()
                  << "': " << std::strerror(err)
                  << "; nothing was created.\n";
        return 1;
    }
    for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
        // Duplicate the parent fd before mkdirat so a folder
        // init creates is always recorded for rollback, even
        // if a later step fails.
        Fd parentCopy = dupFd(dirFd.get(), err);
        if (!parentCopy) {
            rollbackDirs();
            std::cerr << "claw init: cannot create project folder: "
                      << dir.string() << "\n";
            return 1;
        }
        bool madeDir = false;
        if (mkdirAt(dirFd.get(), it->c_str(), err)) {
            madeDir = true;
        } else if (err != EEXIST) {
            rollbackDirs();
            std::cerr << "claw init: cannot create project folder: "
                      << dir.string() << ": " << std::strerror(err)
                      << "\n";
            return 1;
        }
        // EEXIST: a folder appeared after preflight. Pin it
        // without following a symlink; if it is a symlink,
        // openDirAt fails and nothing is written through it.
        // It is not ours, so it is not rolled back either.
        Fd next = openDirAt(dirFd.get(), it->c_str(), err);
        if (!next) {
            rollbackDirs();
            std::cerr << "claw init: '" << *it
                      << "' inside the project path is not a real "
                         "folder ("
                      << std::strerror(err)
                      << "), so init will not write through it; "
                         "nothing was created. Hint: move it aside, "
                         "then run `claw init` again.\n";
            return 1;
        }
        if (madeDir) {
            FileIdentity identity;
            if (identityOfFd(next.get(), identity, err)) {
                created.push_back(CreatedDir{std::move(parentCopy),
                                             *it, identity});
            }
        }
        dirFd = std::move(next);
    }

    // Re-check inside the pinned folder: preflight saw the
    // path, this sees the real directory init will write to.
    struct stat st {};
    if (statAtNoFollow(dirFd.get(), "claw.toml", st, err)) {
        rollbackDirs();
        std::cerr << "claw init: " << manifest.string()
                  << " already exists; this folder is already a Claw "
                     "project. Nothing was changed.\n";
        return 1;
    }
    bool keepEntry = false;
    if (statAtNoFollow(dirFd.get(), "main.cat", st, err)) {
        if (!S_ISREG(st.st_mode)) {
            rollbackDirs();
            std::cerr << "claw init: " << entry.string()
                      << " already exists but is not a regular file, so "
                         "init will not write through it; nothing was "
                         "created. Hint: move it aside, then run `claw "
                         "init` again.\n";
            return 1;
        }
        keepEntry = true;
    }

    Fd writtenEntryFd;
    if (!keepEntry) {
        Fd entryFd = createFileExclusiveAt(dirFd.get(), "main.cat", err);
        if (!entryFd ||
            !writeAll(entryFd.get(),
                      "fn main() -> Int32 {\n    println(\"Hello, "
                      "Cat!\")\n    return 0\n}\n",
                      err)) {
            const int writeErr = err;
            if (entryFd) {
                int ignored = 0;
                unlinkIfSameInodeAt(dirFd.get(), "main.cat",
                                    entryFd.get(), ignored);
            }
            rollbackDirs();
            std::cerr << "claw init: cannot write file: " << entry.string()
                      << ": " << std::strerror(writeErr)
                      << "; nothing was written through a symlink or "
                         "over an existing file.\n";
            return 1;
        }
        writtenEntryFd = std::move(entryFd);
    }
    const std::string manifestText =
        "[project]\nname = \"" + escapeTomlBasicString(name) +
        "\"\nversion = \"0.1.0\"\nedition = \"" +
        claw::frontend::compat::currentEdition() + "\"\n"
        "entry = \"main.cat\"\n\n[dependencies]\n";
    Fd manifestFd = createFileExclusiveAt(dirFd.get(), "claw.toml", err);
    if (!manifestFd || !writeAll(manifestFd.get(), manifestText, err)) {
        const int writeErr = err;
        int ignored = 0;
        if (manifestFd) {
            unlinkIfSameInodeAt(dirFd.get(), "claw.toml",
                                manifestFd.get(), ignored);
        }
        if (writtenEntryFd) {
            unlinkIfSameInodeAt(dirFd.get(), "main.cat",
                                writtenEntryFd.get(), ignored);
        }
        rollbackDirs();
        std::cerr << "claw init: cannot write file: " << manifest.string()
                  << ": " << std::strerror(writeErr)
                  << "; nothing was written through a symlink or over "
                     "an existing file.\n";
        return 1;
    }

    std::cout << "Created project " << name << " (" << manifest.string()
              << ", " << entry.string()
              << (keepEntry ? "; kept the existing main.cat" : "")
              << ")\n";
    return 0;
}
#endif
} // namespace

// `claw init [folder]`: create claw.toml + root main.cat (the one
// An explicitly named symlink folder is followed to its real
// target (ratified design decision, 26 Dec 2026): canonicalization pins the real
// folder, the project is created there, and the name comes
// from the path the user gave. Symlinks swapped in after
// preflight, or planted inside the folder, are never written
// through.
// fn main of a project lives in root main.cat, declared by
// entry = "main.cat"). Everything that can refuse is checked
// before anything is created or written, so a refused init
// leaves the folder exactly as it was: the folder name must be
// usable as the TOML project name (valid UTF-8; quotes,
// backslashes, spaces, and unicode are escaped, not rejected),
// an existing claw.toml means the folder is already a project,
// and an existing main.cat is kept only when it is a regular
// file -- a symlink or folder there is never written through.
// main.cat is written before claw.toml, so the manifest is the
// commit marker: an interrupted init can simply be rerun.
int runInitCommand(int argc, char** argv) {
    if (argc > 3 || (argc > 2 && std::string_view(argv[2]).rfind("-", 0) == 0)) {
        std::cerr << cliErrorPrefix() << (argc > 3
            ? "claw init: unexpected extra argument '" + std::string(argv[3]) + "'."
            : "claw init: unknown option " + std::string(argv[2]) + ".") << "\n";
        printCommandHelp("init", true);
        return 1;
    }
    const fs::path dir = argc > 2 ? argv[2] : ".";
    std::error_code ec;
    fs::path absoluteDir = fs::absolute(dir, ec).lexically_normal();
    // A trailing separator (`claw init my_project/`) leaves an
    // empty filename; step up to the named folder itself. The
    // filesystem root stays nameless and is refused below.
    while (absoluteDir.filename().empty() &&
           absoluteDir.parent_path() != absoluteDir) {
        absoluteDir = absoluteDir.parent_path();
    }
    if (ec) {
        std::cerr << "claw init: cannot resolve project folder: " << dir.string() << "\n";
        return 1;
    }
    const std::string name = absoluteDir.filename().string();
    if (name.empty() || name == "." || name == "..") {
        std::cerr << "claw init: cannot derive a project name from '" << dir.string()
                  << "'; nothing was created. Hint: run `claw init <folder>` with a named "
                     "folder, for example `claw init my_project`.\n";
        return 1;
    }
    if (!isValidUtf8(name)) {
        std::cerr << "claw init: the folder name is not valid UTF-8, so it cannot be written "
                     "as the project name in claw.toml; nothing was created. "
                     "Hint: rename the folder to a UTF-8 name, then run `claw init` again.\n";
        return 1;
    }
    std::error_code dirEc;
    if (lexists(dir) && !fs::is_directory(dir, dirEc)) {
        std::cerr << nonFolderRefusal(dir);
        return 1;
    }
    const fs::path manifest = dir / "claw.toml";
    const fs::path entry = dir / "main.cat";
    if (lexists(manifest)) {
        std::error_code manifestEc;
        const auto manifestStatus =
            fs::symlink_status(manifest, manifestEc);
        if (!manifestEc &&
            manifestStatus.type() == fs::file_type::symlink) {
            std::cerr << "claw init: " << manifest.string()
                      << " is a symlink, so init will not write through it; "
                         "nothing was changed. Hint: move the symlink aside, "
                         "then run `claw init` again.\n";
            return 1;
        }
        std::cerr << "claw init: " << manifest.string()
                  << " already exists; this folder is already a Claw project. Nothing was changed.\n";
        return 1;
    }
    // POSIX init re-derives this inside the pinned folder.
    [[maybe_unused]] bool keepEntry = false;
    if (lexists(entry)) {
        std::error_code statusEc;
        const auto status = fs::symlink_status(entry, statusEc);
        if (statusEc || !fs::is_regular_file(status)) {
            const bool isSymlink =
                !statusEc &&
                status.type() == fs::file_type::symlink;
            std::cerr << "claw init: " << entry.string()
                      << (isSymlink
                              ? " is a symlink, so init will not write "
                                "through it; nothing was created. Hint: "
                                "move the symlink aside, then run "
                                "`claw init` again.\n"
                              : " already exists but is not a regular file, so init will not write "
                                "through it; nothing was created. Hint: move it aside, then run "
                                "`claw init` again.\n");
            return 1;
        }
        keepEntry = true;
    }

#if defined(CLAW_DRIVER_FS_POSIX)
    return executeInitPosix(dir, absoluteDir, name, manifest, entry);
#else
    // Remember which ancestor folders init is about to create so
    // a failed init can roll them back (deepest first, and only
    // while still empty: fs::remove on a folder refuses otherwise).
    std::vector<fs::path> createdDirs;
    for (fs::path ancestor = absoluteDir; !lexists(ancestor);
         ancestor = ancestor.parent_path()) {
        createdDirs.push_back(ancestor);
        if (ancestor == ancestor.parent_path()) {
            break;
        }
    }
    const auto rollbackDirs = [&createdDirs]() {
        for (const auto& created : createdDirs) {
            std::error_code removeEc;
            fs::remove(created, removeEc);
        }
    };

    fs::create_directories(dir, ec);
    if (ec || !fs::is_directory(dir)) {
        rollbackDirs();
        std::cerr << "claw init: cannot create project folder: " << dir.string() << "\n";
        return 1;
    }

    bool wroteEntry = false;
    if (!keepEntry) {
        bool createdEntry = false;
        wroteEntry = writeNewFile(
            entry, "fn main() -> Int32 {\n    println(\"Hello, Cat!\")\n    return 0\n}\n",
            createdEntry);
        if (!wroteEntry) {
            if (createdEntry) {
                std::error_code removeEc;
                fs::remove(entry, removeEc);
            }
            rollbackDirs();
            std::cerr << "claw init: cannot write file: " << entry.string() << "\n";
            return 1;
        }
    }
    const std::string manifestText =
        "[project]\nname = \"" + escapeTomlBasicString(name) +
        "\"\nversion = \"0.1.0\"\nedition = \"" +
        claw::frontend::compat::currentEdition() + "\"\n"
        "entry = \"main.cat\"\n\n[dependencies]\n";
    bool createdManifest = false;
    if (!writeNewFile(manifest, manifestText, createdManifest)) {
        if (createdManifest) {
            std::error_code removeEc;
            fs::remove(manifest, removeEc);
        }
        if (wroteEntry) {
            std::error_code removeEc;
            fs::remove(entry, removeEc);
        }
        rollbackDirs();
        std::cerr << "claw init: cannot write file: " << manifest.string() << "\n";
        return 1;
    }

    std::cout << "Created project " << name << " (" << manifest.string() << ", "
              << entry.string() << (keepEntry ? "; kept the existing main.cat" : "")
              << ")\n";
    return 0;
#endif
}

} // namespace driver_detail

} // namespace claw::driver
