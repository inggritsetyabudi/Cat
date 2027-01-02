#include "claw_driver/workspace/workspace_internal.h"

#include "claw_tools/package_manager/paw_sha256.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <system_error>
#include <unordered_set>
#include <utility>

// paw.lock + the Paw package cache, claw's read-only side of
// the package contract (ratified 2026-12-31):
//
// - Paw is the separate package manager. It edits the one
//   manifest (claw.toml; there is no paw.toml), writes
//   paw.lock beside it, and owns ~/.paw (PAW_HOME overrides).
// - claw never touches the network and never writes ~/.paw.
//   A locked dependency (registry version, or git pinned by
//   tag/rev) resolves from paw.lock to the immutable cache
//   folder
//   $PAW_HOME/cache/packages/<name>-<version>-<sha256>/,
//   whose lib.cat gate is then loaded exactly like a path
//   dependency. A missing or invalid lockfile, lock entry or
//   cache package is a named diagnostic tutoring `paw fetch`;
//   it is never an opaque binding and never a silent download.
// - Folders are lazy: claw creates nothing under ~/.claw or
//   ~/.paw, at build time or otherwise.
//
// What claw verifies here is identity and content: the lock
// entry matches the manifest declaration in source as well
// as version (a registry version declaration only matches a
// `registry` lock source, never a git pin that happens to
// carry the same version, and a git declaration only matches
// its locked git URL, and the pinned revision when
// rev-pinned), the cache folder name carries the locked
// name/version/checksum, the cached claw.toml agrees (name,
// version, entry = "lib.cat") with a root lib.cat present,
// and the cached contents re-hash to the locked SHA-256
// under the canonical tree checksum Paw defined at fetch
// time (i73): every regular file in byte-sorted
// relative-path order, framed path NUL size NUL contents
// NUL. Identity alone proved the folder was named for a
// checksum, not that its bytes still were that checksum --
// a same-size edit inside the cache (40 -> 97, so the
// program prints 99 instead of the locked 42) built and ran
// silently. The re-hash runs once per cache package per
// load, offline, before any cached source loads; a mismatch
// is a named diagnostic tutoring `paw fetch`, never a
// silent repair, download, or fallback to the tampered
// bytes. Local path dependencies are not locked and are
// never re-hashed against paw.lock: editing one is the
// user's own source changing, not cache tampering.

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

namespace {

std::string trimCopy(const std::string& text) {
    const size_t first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    const size_t last = text.find_last_not_of(" \t\r");
    return text.substr(first, last - first + 1);
}

bool isLowerHex(const std::string& text, size_t length) {
    if (text.size() != length) return false;
    for (const char ch : text) {
        const bool digit = ch >= '0' && ch <= '9';
        const bool lower = ch >= 'a' && ch <= 'f';
        if (!digit && !lower) return false;
    }
    return true;
}

// Exact SemVer core "MAJOR.MINOR.PATCH": three numeric
// components, no leading zeros (except "0" itself), no
// pre-release/build suffix in lock format version 1.
bool isExactVersion(const std::string& text) {
    size_t start = 0;
    int components = 0;
    while (start <= text.size()) {
        const size_t dot = text.find('.', start);
        const std::string part = text.substr(
            start, dot == std::string::npos ? std::string::npos
                                            : dot - start);
        if (part.empty() || part.size() > 9) return false;
        if (part.size() > 1 && part.front() == '0') return false;
        for (const char ch : part) {
            if (ch < '0' || ch > '9') return false;
        }
        ++components;
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    return components == 3;
}

bool isDependencyName(const std::string& name) {
    if (name.empty() || name.front() < 'a' || name.front() > 'z') {
        return false;
    }
    for (const char ch : name) {
        const bool ok = (ch >= 'a' && ch <= 'z') ||
                        (ch >= '0' && ch <= '9') || ch == '_';
        if (!ok) return false;
    }
    return name != "work" && name != "std" && name != "core" &&
           name != "sys" && name != "main" && name != "lib" &&
           name != "super";
}

bool isLockSource(const std::string& source) {
    if (source == "registry") return true;
    // git+<url>#<40-hex revision>: one source, pinned exactly.
    // The URL must be one Paw would fetch (same rules as the
    // manifest git form): no option shape, no `::` transport
    // (ext:: runs a command), no unknown scheme, and no
    // authority starting with '-' (ssh would read it as an
    // option). A tampered lock must not smuggle a source no
    // declaration could have produced.
    if (source.rfind("git+", 0) != 0) return false;
    const size_t hash = source.rfind('#');
    if (hash == std::string::npos || hash <= 4) return false;
    if (!isLowerHex(source.substr(hash + 1), 40)) return false;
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
        if (authority >= url.size() || url[authority] == '-') {
            return false;
        }
        return true;
    }
    return url.find("::") == std::string::npos;
}

// Lock entries are strictly sorted by name (the parser
// rejects any other order), so a lookup is a binary search,
// never a scan: a tampered lock with tens of thousands of
// chained entries must fail by name in milliseconds, not
// hang the build in a quadratic graph walk.
const PawLockEntry* findLockEntry(
    const std::vector<PawLockEntry>& entries,
    const std::string& name) {
    const auto it = std::lower_bound(
        entries.begin(), entries.end(), name,
        [](const PawLockEntry& entry, const std::string& value) {
            return entry.name < value;
        });
    if (it == entries.end() || it->name != name) return nullptr;
    return &*it;
}

// A double-quoted lock string with no escapes: lock values are
// names, versions, sources and checksums, none of which need
// escaping, so an escape is a malformed lock, not a form.
bool parseLockString(const std::string& value, std::string* out) {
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
}

std::optional<std::filesystem::path> envPath(const char* name) {
#if defined(_WIN32)
    // The wide environment is the exact text: getenv decodes
    // through the ANSI codepage, so a PAW_HOME/CLAW_HOME (or
    // USERPROFILE) outside that codepage named a folder that
    // does not exist. Paw reads the same wide form, so both
    // tools name one home.
    const std::wstring wideName(name, name + std::strlen(name));
    const wchar_t* wideValue = _wgetenv(wideName.c_str());
    if (wideValue == nullptr || *wideValue == L'\0') {
        return std::nullopt;
    }
    std::wstring text(wideValue);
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
    // A quoted "~/..." in a shell profile or CI variable is
    // not expanded by the shell; expand the one leading form
    // here so PAW_HOME="~/paw" names the same home as ~/.paw
    // instead of a literal "~" folder under the cwd. A
    // relative home otherwise resolves against the cwd (the
    // searched absolute path is named in diagnostics).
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
    return std::filesystem::path(
        std::u8string(text.begin(), text.end()));
#endif
}

// Paw's fetch bounds, enforced again on the claw side: a
// cache tree over them is not a tree Paw installed, and the
// bounds also cap the re-hash work one locked package can
// demand of a build (256 MiB of source at most, hashed once
// per load). The same numbers live in paw_fetch.cpp; the
// package tests pin both sides against one canonical
// checksum recomputed independently.
constexpr size_t kMaxCacheFiles = 10000;
constexpr uint64_t kMaxCacheFileBytes = 64ull * 1024 * 1024;
constexpr uint64_t kMaxCacheTotalBytes = 256ull * 1024 * 1024;

// One regular file of a cache tree, relative path in POSIX
// form (the canonical checksum's path spelling).
struct CacheFile {
    std::string relative;
    std::filesystem::path absolute;
    uint64_t size = 0;
};

// The canonical package tree checksum (defined with
// `paw fetch`, documented in docs/getting_started/
// PACKAGES.md): SHA-256 over every regular file except the
// top-level .git -- which the cache walk has already
// rejected outright, so every file collected here is hashed
// -- in byte-sorted relative-path order, each framed as
// <relative path> NUL <decimal byte size> NUL <contents> NUL.
// File modes are not part of the checksum: the cache is
// read-only and a package has no build scripts or prebuilt
// binaries to run. Returns nullopt when a file cannot be
// read or changes size while hashing; the caller names that
// as an unreadable cache, never as a match.
std::optional<std::string> cacheTreeChecksum(
    std::vector<CacheFile> files) {
    std::sort(files.begin(), files.end(),
              [](const CacheFile& a, const CacheFile& b) {
                  return a.relative < b.relative;
              });
    paw::Sha256 hash;
    const char nul = '\0';
    for (const auto& file : files) {
        hash.update(file.relative);
        hash.update(&nul, 1);
        hash.update(std::to_string(file.size));
        hash.update(&nul, 1);
        std::ifstream input(file.absolute, std::ios::binary);
        if (!input) return std::nullopt;
        std::array<char, 65536> chunk{};
        uint64_t readTotal = 0;
        while (input) {
            input.read(chunk.data(),
                       static_cast<std::streamsize>(chunk.size()));
            const std::streamsize got = input.gcount();
            if (got > 0) {
                hash.update(chunk.data(),
                            static_cast<size_t>(got));
                readTotal += static_cast<uint64_t>(got);
            }
        }
        if (readTotal != file.size) return std::nullopt;
        hash.update(&nul, 1);
    }
    return hash.hexDigest();
}

} // namespace

namespace workspace_detail {

// $PAW_HOME, else ~/.paw (one rule on every OS; USERPROFILE is
// the Windows home). Reading only: claw creates nothing here.
std::filesystem::path pawHomeDir() {
    if (const auto env = envPath("PAW_HOME")) return *env;
    if (const auto home = envPath("HOME")) return *home / ".paw";
    if (const auto profile = envPath("USERPROFILE")) {
        return *profile / ".paw";
    }
    return std::filesystem::path(".paw");
}

// $CLAW_HOME, else ~/.claw. Same one-rule layout as Paw.
std::filesystem::path clawHomeDir() {
    if (const auto env = envPath("CLAW_HOME")) return *env;
    if (const auto home = envPath("HOME")) return *home / ".claw";
    if (const auto profile = envPath("USERPROFILE")) {
        return *profile / ".claw";
    }
    return std::filesystem::path(".claw");
}

} // namespace workspace_detail

const std::vector<PawLockEntry>& ProjectLoader::pawLock(
    const std::filesystem::path& importerPath, SourceSpan span) {
    if (pawLockEntries.has_value()) return *pawLockEntries;
    const auto root = project.packages.empty()
        ? project.packageRoot
        : project.packages.front().root;
    const auto lockPath = normalizePath(root / "paw.lock");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(lockPath, ec)) {
        // A paw.lock that exists but is not a regular file (a
        // folder, a dangling link) is a corrupt lockfile, not
        // a missing one; name it as such.
        if (std::filesystem::exists(
                std::filesystem::symlink_status(lockPath, ec))) {
            throwDiagnostic(importerPath, "module",
                "Invalid paw.lock: '" + pathText(lockPath) +
                "' exists but is not a regular file. Hint: "
                "paw.lock is written by Paw; remove that entry "
                "and run `paw fetch` to regenerate it.",
                span);
        }
        throwDiagnostic(importerPath, "module",
            "This project declares a locked dependency but has "
            "no paw.lock at '" + pathText(lockPath) +
            "'. claw build is offline and never downloads "
            "packages. Hint: run `paw fetch` in '" + pathText(root) +
            "' (Paw, the package manager, resolves claw.toml, "
            "writes paw.lock and fills the package cache), or "
            "declare the dependency with a local path instead: "
            "name = { path = \"../name\" }.",
            span);
    }
    const std::string text = readFileText(lockPath);
    auto fail = [&](size_t line, const std::string& message) {
        throwDiagnostic(lockPath, "module",
            "Invalid paw.lock: " + message +
            " Hint: paw.lock is written by Paw; restore it "
            "from version control, or delete it whole and run "
            "`paw fetch` to re-pin explicitly instead of "
            "editing it by hand.",
            SourceSpan{line, 1, 1});
    };

    std::vector<PawLockEntry> entries;
    bool sawVersion = false;
    PawLockEntry* current = nullptr;
    // Which keys the current [[package]] already carries, so a
    // duplicate or a missing key is named, never guessed.
    bool seenName = false, seenVersion = false, seenSource = false,
         seenSha = false, seenDeps = false;
    auto finishEntry = [&](size_t line) {
        if (current == nullptr) return;
        if (!seenName || !seenVersion || !seenSource || !seenSha ||
            !seenDeps) {
            fail(line, "a [[package]] entry is missing one of "
                       "name, version, source, sha256, "
                       "dependencies.");
        }
        if (!entries.empty() && entries.size() >= 2 &&
            entries[entries.size() - 2].name >= current->name) {
            fail(line, "entries must be sorted by package name "
                       "('" + entries[entries.size() - 2].name +
                       "' before '" + current->name +
                       "'); the lockfile is deterministic.");
        }
        current = nullptr;
    };

    size_t lineNumber = 0;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t newline = text.find('\n', start);
        const std::string raw = text.substr(
            start, newline == std::string::npos
                       ? std::string::npos
                       : newline - start);
        ++lineNumber;
        const std::string line = trimCopy(raw);
        start = newline == std::string::npos ? text.size() + 1
                                            : newline + 1;
        if (line.empty() || line.front() == '#') continue;
        if (line == "[[package]]") {
            if (!sawVersion) {
                fail(lineNumber,
                     "the first entry must be `version = 1`.");
            }
            finishEntry(lineNumber);
            entries.push_back(PawLockEntry{});
            current = &entries.back();
            seenName = seenVersion = seenSource = seenSha =
                seenDeps = false;
            continue;
        }
        const size_t equalPos = line.find('=');
        if (equalPos == std::string::npos) {
            fail(lineNumber, "expected `key = value` or "
                             "`[[package]]`, got '" + line + "'.");
        }
        const std::string key = trimCopy(line.substr(0, equalPos));
        const std::string value = trimCopy(line.substr(equalPos + 1));
        if (current == nullptr) {
            if (key != "version" || sawVersion) {
                fail(lineNumber, "only `version = 1` may appear "
                                 "before the first [[package]].");
            }
            if (value != "1") {
                fail(lineNumber,
                     "lock format version '" + value +
                     "' is not supported by this claw (it reads "
                     "version 1). Hint: upgrade claw, or run "
                     "`paw fetch` with a Paw that writes "
                     "version 1.");
            }
            sawVersion = true;
            continue;
        }
        std::string parsed;
        if (key == "dependencies") {
            if (seenDeps) fail(lineNumber, "duplicate key "
                                           "'dependencies'.");
            seenDeps = true;
            if (value.size() < 2 || value.front() != '[' ||
                value.back() != ']') {
                fail(lineNumber, "dependencies must be a list "
                                 "like [\"other 0.2.0\"].");
            }
            const std::string inner =
                trimCopy(value.substr(1, value.size() - 2));
            if (!inner.empty()) {
                size_t itemStart = 0;
                while (itemStart <= inner.size()) {
                    const size_t comma = inner.find(',', itemStart);
                    const std::string item = trimCopy(inner.substr(
                        itemStart,
                        comma == std::string::npos
                            ? std::string::npos
                            : comma - itemStart));
                    std::string dep;
                    if (!parseLockString(item, &dep)) {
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
                    if (!current->dependencies.empty() &&
                        current->dependencies.back() >= dep) {
                        fail(lineNumber,
                             "dependencies of '" + current->name +
                             "' must be sorted and unique.");
                    }
                    current->dependencies.push_back(dep);
                    if (comma == std::string::npos) break;
                    itemStart = comma + 1;
                }
            }
            continue;
        }
        if (!parseLockString(value, &parsed)) {
            fail(lineNumber, "key '" + key +
                             "' must be a double-quoted string "
                             "without escapes.");
        }
        if (key == "name") {
            if (seenName) fail(lineNumber, "duplicate key 'name'.");
            seenName = true;
            if (!isDependencyName(parsed)) {
                fail(lineNumber, "package name '" + parsed +
                                 "' is not a lowercase dependency "
                                 "name.");
            }
            current->name = parsed;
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
            current->version = parsed;
        } else if (key == "source") {
            if (seenSource) {
                fail(lineNumber, "duplicate key 'source'.");
            }
            seenSource = true;
            if (!isLockSource(parsed)) {
                fail(lineNumber, "source '" + parsed +
                                 "' must be \"registry\" or "
                                 "\"git+<url>#<40-hex revision>\".");
            }
            current->source = parsed;
        } else if (key == "sha256") {
            if (seenSha) fail(lineNumber, "duplicate key 'sha256'.");
            seenSha = true;
            if (!isLowerHex(parsed, 64)) {
                fail(lineNumber, "sha256 must be 64 lowercase "
                                 "hex digits.");
            }
            current->sha256 = parsed;
        } else {
            fail(lineNumber, "unknown key '" + key +
                             "' in [[package]] (keys are name, "
                             "version, source, sha256, "
                             "dependencies).");
        }
    }
    finishEntry(lineNumber);
    if (!sawVersion) {
        fail(1, "the first entry must be `version = 1`.");
    }
    // Graph closure: every locked dependency names another
    // locked package at that exact version, and no package
    // depends on itself. One name has one version in a graph,
    // so a second entry for a name is already excluded by the
    // sorted-order check above.
    for (const auto& entry : entries) {
        for (const auto& dep : entry.dependencies) {
            const size_t space = dep.find(' ');
            const std::string depName = dep.substr(0, space);
            const std::string depVersion = dep.substr(space + 1);
            if (depName == entry.name) {
                fail(1, "package '" + entry.name +
                        "' depends on itself.");
            }
            const PawLockEntry* it = findLockEntry(entries, depName);
            if (it == nullptr || it->version != depVersion) {
                fail(1, "package '" + entry.name +
                        "' depends on '" + dep +
                        "', which paw.lock does not lock at that "
                        "version; the lockfile must cover the "
                        "whole graph.");
            }
        }
    }
    // The locked graph is a DAG: a dependency cycle is not a
    // graph Paw can resolve (one name, one version, and no
    // package may need itself to build), so a cyclic lock is
    // invalid even when no import walks the cycle.
    {
        // Iterative DFS: chain depth in a tampered lock is
        // not compiler stack depth.
        std::vector<int> state(entries.size(), 0);
        for (size_t root = 0; root < entries.size(); ++root) {
            if (state[root] != 0) continue;
            std::vector<std::pair<size_t, size_t>> stack;
            stack.emplace_back(root, 0);
            state[root] = 1;
            while (!stack.empty()) {
                auto& [index, nextDep] = stack.back();
                if (nextDep >= entries[index].dependencies.size()) {
                    state[index] = 2;
                    stack.pop_back();
                    continue;
                }
                const std::string& dep =
                    entries[index].dependencies[nextDep++];
                const std::string depName =
                    dep.substr(0, dep.find(' '));
                const PawLockEntry* it =
                    findLockEntry(entries, depName);
                // Closure above already proved the entry
                // exists at the locked version.
                const size_t depIndex =
                    static_cast<size_t>(it - entries.data());
                if (state[depIndex] == 1) {
                    fail(1, "the locked graph has a dependency "
                            "cycle through '" + depName +
                            "'; packages must form a DAG.");
                }
                if (state[depIndex] == 0) {
                    state[depIndex] = 1;
                    stack.emplace_back(depIndex, 0);
                }
            }
        }
    }
    project.pawLockPath = lockPath;
    pawLockEntries = std::move(entries);
    return *pawLockEntries;
}

std::pair<std::filesystem::path, ProjectConfig>
ProjectLoader::validateCachePackage(
    const PawLockEntry& entry,
    const std::filesystem::path& importerPath, SourceSpan span) {
    const auto cacheRoot = normalizePath(
        pawHomeDir() / "cache" / "packages" /
        (entry.name + "-" + entry.version + "-" + entry.sha256));
    std::error_code ec;
    if (std::filesystem::is_symlink(cacheRoot, ec) ||
        !std::filesystem::is_directory(cacheRoot, ec) ||
        !hasProjectManifest(cacheRoot)) {
        throwDiagnostic(importerPath, "module",
            "Locked package '" + entry.name + " " + entry.version +
            "' is not in the Paw cache at '" +
            pathText(cacheRoot) +
            "'. claw build is offline and never downloads "
            "packages. Hint: run `paw fetch` to fill the cache "
            "(PAW_HOME selects the cache home, default "
            "~/.paw), then build again.",
            span);
    }
    const bool alreadyValidated =
        validatedCacheRoots.count(pathText(cacheRoot)) != 0;
    std::vector<CacheFile> cacheFiles;
    if (!alreadyValidated) {
        // The cache is immutable and checksum-named: nothing
        // inside it may link out. A symlinked manifest,
        // lib.cat or submodule would let the folder named by
        // one checksum load bytes from anywhere on disk, so
        // the whole tree is walked once per load and any link
        // (or non-file entry) is named. PAW_HOME itself may
        // be a symlink -- that is the user's home, not a
        // package escaping its checksum. The walk also
        // collects every regular file for the content re-hash
        // below, under Paw's fetch bounds.
        std::vector<std::string> directories;
        uint64_t totalBytes = 0;
        for (const auto& item :
             std::filesystem::recursive_directory_iterator(
                 cacheRoot, ec)) {
            std::error_code itemEc;
            const std::string relative = genericUtf8(
                item.path().lexically_relative(cacheRoot));
            // Paw's extraction rules are part of the cached
            // package's identity: no top-level .git (the tree
            // checksum excludes it, so a planted .git would
            // otherwise ride along unhashed), no .gitmodules,
            // no prebuilt binaries.
            const size_t dot = relative.rfind('.');
            const size_t slash = relative.rfind('/');
            const size_t baseStart =
                slash == std::string::npos ? 0 : slash + 1;
            std::string extension =
                dot == std::string::npos || dot <= baseStart
                    ? std::string{}
                    : relative.substr(dot);
            for (char& ch : extension) {
                if (ch >= 'A' && ch <= 'Z') {
                    ch = static_cast<char>(ch + 32);
                }
            }
            if (relative == ".git" ||
                relative.rfind(".git/", 0) == 0 ||
                relative == ".gitmodules" ||
                extension == ".o" || extension == ".obj" ||
                extension == ".so" || extension == ".a" ||
                extension == ".lib" || extension == ".dll" ||
                extension == ".dylib" || extension == ".exe") {
                throwDiagnostic(importerPath, "module",
                    "Cached package '" + entry.name + "' at '" +
                    pathText(cacheRoot) + "' contains '" +
                    relative +
                    "', which Paw never caches: a cached "
                    "package is plain source, with no .git, no "
                    "submodules and no prebuilt binaries. "
                    "Hint: run `paw fetch` to restore the "
                    "cache, or delete that cache folder and "
                    "fetch again.",
                    span);
            }
            if (item.is_symlink(itemEc) ||
                (!item.is_regular_file(itemEc) &&
                 !item.is_directory(itemEc))) {
                throwDiagnostic(importerPath, "module",
                    "Cached package '" + entry.name + "' at '" +
                    pathText(cacheRoot) + "' contains '" +
                    genericUtf8(
                        item.path().lexically_relative(cacheRoot)) +
                    "', which is not a regular file; the "
                    "immutable cache holds plain source only, "
                    "with no links out of the package. Hint: "
                    "run `paw fetch` to restore the cache, or "
                    "delete that cache folder and fetch again.",
                    span);
            }
            // Package paths are plain POSIX relative paths
            // (Paw's extraction rule): a control, backslash
            // or quote character is not a path Paw caches,
            // and the checksum framing never has to guess at
            // its spelling.
            for (const char ch : relative) {
                const auto byte = static_cast<unsigned char>(ch);
                if (byte < 0x20 || byte == 0x7F || ch == '\\' ||
                    ch == '"') {
                    throwDiagnostic(importerPath, "module",
                        "Cached package '" + entry.name +
                        "' at '" + pathText(cacheRoot) +
                        "' contains a path with a control, "
                        "backslash or quote character, which "
                        "Paw never caches: package paths are "
                        "plain POSIX relative paths. Hint: "
                        "delete that cache folder and run "
                        "`paw fetch` again to restore it.",
                        span);
                }
            }
            if (item.is_directory(itemEc)) {
                directories.push_back(relative);
                continue;
            }
            const uint64_t size = item.file_size(itemEc);
            if (itemEc) {
                throwDiagnostic(importerPath, "module",
                    "Cached package '" + entry.name + "' at '" +
                    pathText(cacheRoot) +
                    "' cannot be read. Hint: run `paw fetch` "
                    "to restore the cache.",
                    span);
            }
            if (size > kMaxCacheFileBytes) {
                throwDiagnostic(importerPath, "module",
                    "Cached package '" + entry.name + "' at '" +
                    pathText(cacheRoot) + "' contains '" +
                    relative + "' at " + std::to_string(size) +
                    " bytes, over the 64 MiB per-file fetch "
                    "bound; Paw never caches it, so the "
                    "immutable cache was modified. Hint: "
                    "delete that cache folder and run "
                    "`paw fetch` again to restore it.",
                    span);
            }
            totalBytes += size;
            if (totalBytes > kMaxCacheTotalBytes) {
                throwDiagnostic(importerPath, "module",
                    "Cached package '" + entry.name + "' at '" +
                    pathText(cacheRoot) +
                    "' is over the 256 MiB total fetch bound; "
                    "Paw never caches it, so the immutable "
                    "cache was modified. Hint: delete that "
                    "cache folder and run `paw fetch` again "
                    "to restore it.",
                    span);
            }
            cacheFiles.push_back(
                CacheFile{relative, item.path(), size});
            if (cacheFiles.size() > kMaxCacheFiles) {
                throwDiagnostic(importerPath, "module",
                    "Cached package '" + entry.name + "' at '" +
                    pathText(cacheRoot) + "' has over " +
                    std::to_string(kMaxCacheFiles) +
                    " files, over the fetch bound; Paw never "
                    "caches it, so the immutable cache was "
                    "modified. Hint: delete that cache folder "
                    "and run `paw fetch` again to restore it.",
                    span);
            }
        }
        if (ec) {
            throwDiagnostic(importerPath, "module",
                "Cached package '" + entry.name + "' at '" +
                pathText(cacheRoot) +
                "' cannot be read. Hint: run `paw fetch` to "
                "restore the cache.",
                span);
        }
        // Paw installs files only, so an empty folder is
        // tampering the checksum cannot see (it hashes
        // files); name it instead of letting it ride along
        // unhashed inside the immutable folder.
        std::unordered_set<std::string> holdingFiles;
        for (const auto& file : cacheFiles) {
            size_t slash = file.relative.find('/');
            while (slash != std::string::npos) {
                holdingFiles.insert(
                    file.relative.substr(0, slash));
                slash = file.relative.find('/', slash + 1);
            }
        }
        for (const auto& directory : directories) {
            if (holdingFiles.count(directory) == 0) {
                throwDiagnostic(importerPath, "module",
                    "Cached package '" + entry.name + "' at '" +
                    pathText(cacheRoot) +
                    "' contains empty folder '" + directory +
                    "'; Paw installs package files only, so "
                    "the immutable cache was modified. Hint: "
                    "delete that cache folder and run "
                    "`paw fetch` again to restore it.",
                    span);
            }
        }
    }
    ProjectConfig config = loadProjectConfig(cacheRoot / "claw.toml");
    if (config.name != entry.name ||
        config.version != entry.version ||
        config.entry != "lib.cat") {
        throwDiagnostic(importerPath, "module",
            "Cached package at '" + pathText(cacheRoot) +
            "' does not match paw.lock: it declares name '" +
            config.name + "', version " + config.version +
            ", entry \"" + config.entry + "\", but the lock "
            "pins '" + entry.name + " " + entry.version +
            "' as a library package. Hint: the cache is "
            "immutable; run `paw fetch` to restore it, or "
            "delete that cache folder and fetch again.",
            span);
    }
    if (!std::filesystem::is_regular_file(cacheRoot / "lib.cat", ec)) {
        throwDiagnostic(importerPath, "module",
            "Cached package '" + entry.name + "' at '" +
            pathText(cacheRoot) +
            "' has no root lib.cat. Hint: run `paw fetch` to "
            "restore the cache package.",
            span);
    }
    // The cached manifest's own dependencies must be exactly
    // the locked graph edges: a path dependency inside the
    // cache would resolve relative to the cache folder and
    // load a package outside the locked graph entirely, and
    // a locked dependency the lock does not cover is not the
    // locked package. Source must match form: a registry
    // version edge only matches a `registry` lock source at
    // that exact version (never a git pin carrying the same
    // version), and a git edge's locked source must match
    // the declared git URL (and rev, when rev-pinned; a tag
    // accepts the revision Paw resolved at fetch time).
    const auto& entries = pawLock(importerPath, span);
    std::vector<std::string> declared;
    for (const auto& [depName, depSpec] : config.dependencies) {
        if (!depSpec.path.empty()) {
            throwDiagnostic(importerPath, "module",
                "Cached package '" + entry.name +
                "' declares path dependency '" + depName +
                "'; a cache package may only depend on locked "
                "dependencies, never on a folder outside the "
                "Paw cache. Hint: run `paw fetch` to restore "
                "the cache; a fetched package declares git or "
                "version dependencies, never path "
                "dependencies.",
                span);
        }
        const PawLockEntry* depIt = findLockEntry(entries, depName);
        if (depSpec.git.empty()) {
            if (depIt == nullptr || depIt->source != "registry" ||
                depIt->version != depSpec.version) {
                throwDiagnostic(importerPath, "module",
                    "Cached package '" + entry.name +
                    "' declares registry dependency '" + depName +
                    " " + depSpec.version +
                    "' but paw.lock pins " +
                    (depIt == nullptr
                         ? std::string("no such package (the "
                                       "lockfile does not cover "
                                       "it)")
                         : "'" + depIt->name + " " + depIt->version +
                               "' from source '" + depIt->source +
                               "'") +
                    "; a version declaration only matches a "
                    "registry lock source, never a git pin with "
                    "the same version. Hint: run `paw fetch` to "
                    "re-resolve and restore the cache; a fetched "
                    "package declares its dependencies in the "
                    "same source form the lock pins.",
                    span);
            }
            declared.push_back(depName + " " + depSpec.version);
            continue;
        }
        const std::string wantPrefix = "git+" + depSpec.git + "#";
        if (depIt == nullptr ||
            depIt->source.rfind(wantPrefix, 0) != 0 ||
            (!depSpec.rev.empty() &&
             depIt->source != wantPrefix + depSpec.rev)) {
            throwDiagnostic(importerPath, "module",
                "Cached package '" + entry.name +
                "' declares git dependency '" + depName +
                "' (" + depSpec.git +
                ") that paw.lock does not pin from that "
                "source; the lockfile must cover the whole "
                "graph. Hint: run `paw fetch` to re-resolve "
                "and restore the cache.",
                span);
        }
        declared.push_back(depName + " " + depIt->version);
    }
    std::sort(declared.begin(), declared.end());
    if (declared != entry.dependencies) {
        throwDiagnostic(importerPath, "module",
            "Cached package '" + entry.name +
            "' declares locked dependencies that paw.lock "
            "does not cover for it; the lockfile must cover "
            "the whole graph. Hint: run `paw fetch` to "
            "re-resolve and restore the cache.",
            span);
    }
    if (!alreadyValidated) {
        // Content, not just identity: re-hash the whole
        // cached tree against the checksum paw.lock pins,
        // once per package per load, before any cached
        // source loads. The identity checks above run first
        // so a tampered manifest, missing gate or escaped
        // edge keeps its specific tutor; anything else that
        // changed -- an edited file, an added or deleted
        // file -- is caught here by the checksum itself.
        // claw is offline: a mismatch never downloads,
        // repairs or falls back to the tampered bytes.
        const std::optional<std::string> digest =
            cacheTreeChecksum(cacheFiles);
        if (!digest.has_value()) {
            throwDiagnostic(importerPath, "module",
                "Cached package '" + entry.name + " " +
                entry.version + "' at '" + pathText(cacheRoot) +
                "' cannot be read for checksum verification. "
                "Hint: delete that cache folder and run "
                "`paw fetch` again to restore it.",
                span);
        }
        if (*digest != entry.sha256) {
            throwDiagnostic(importerPath, "module",
                "Cached package '" + entry.name + " " +
                entry.version + "' at '" + pathText(cacheRoot) +
                "' does not match paw.lock: its contents "
                "hash to " + digest->substr(0, 12) +
                "... but paw.lock pins " +
                entry.sha256.substr(0, 12) +
                "...; the immutable cache was modified, or "
                "the lock checksum is wrong. claw build is "
                "offline and never repairs the cache or "
                "downloads packages. Hint: delete that cache "
                "folder and run `paw fetch` again to restore "
                "it; if paw.lock itself is wrong, restore it "
                "from version control, or delete it whole "
                "and run `paw fetch` to re-pin explicitly.",
                span);
        }
    }
    validatedCacheRoots.insert(pathText(cacheRoot));
    return {cacheRoot, std::move(config)};
}

size_t ProjectLoader::ensureLockedDependency(
    size_t importerPackage, const std::string& name,
    const std::filesystem::path& importerPath, SourceSpan span,
    bool registerPackage) {
    const auto& importer = project.packages[importerPackage];
    const DependencySpec spec =
        importer.config->dependencies.find(name)->second;
    const bool gitForm = !spec.git.empty();
    if (!gitForm && !isExactVersion(spec.version)) {
        throwDiagnostic(importerPath, "module",
            "Version dependency '" + name + "' declares '" +
            spec.version + "', which is not an exact "
            "MAJOR.MINOR.PATCH version. Hint: write " + name +
            " = \"0.1.0\" in claw.toml; version ranges are "
            "resolved by Paw into the exact version paw.lock "
            "pins, and claw only reads the pinned result.",
            span);
    }
    const auto& entries = pawLock(importerPath, span);
    const PawLockEntry* entryIt = findLockEntry(entries, name);
    if (entryIt == nullptr) {
        throwDiagnostic(importerPath, "module",
            (gitForm ? "Git dependency '" + name + "' (" +
                           spec.git + ")"
                     : "Version dependency '" + name + " " +
                           spec.version + "'") +
            " is not in paw.lock. claw build is offline and "
            "never downloads packages. Hint: run `paw fetch` "
            "(Paw resolves claw.toml, updates paw.lock and fills "
            "the package cache), then build again.",
            span);
    }
    const PawLockEntry entry = *entryIt;
    if (gitForm) {
        // The lock must pin the declared git source: same URL,
        // and the same revision when the declaration pins a
        // rev. A tag declaration accepts the revision Paw
        // resolved it to at fetch time; a moved tag is only
        // visible to the next `paw fetch`, never guessed here.
        const std::string wantPrefix = "git+" + spec.git + "#";
        const bool sameUrl =
            entry.source.rfind(wantPrefix, 0) == 0;
        const bool sameRev =
            spec.rev.empty() ||
            entry.source == wantPrefix + spec.rev;
        if (!sameUrl || !sameRev) {
            throwDiagnostic(importerPath, "module",
                "Git dependency '" + name + "' declares " +
                spec.git +
                (spec.rev.empty()
                     ? " tag " + spec.tag
                     : " rev " + spec.rev) +
                " in claw.toml but paw.lock pins source '" +
                entry.source +
                "'; the lockfile is stale. Hint: run "
                "`paw fetch` to re-resolve, or align the "
                "declaration in claw.toml with paw.lock.",
                span);
        }
    } else if (entry.source != "registry") {
        // One source per dependency, and the lock must pin
        // that source: a registry version declaration does
        // not match a git pin that happens to carry the same
        // version. Accepting it would silently resolve a
        // registry declaration from a git repository the
        // declaration never named.
        throwDiagnostic(importerPath, "module",
            "Version dependency '" + name + "' declares "
            "registry version " + spec.version +
            " in claw.toml but paw.lock pins source '" +
            entry.source + "' (version " + entry.version +
            "); the declaration and the lockfile name "
            "different sources for one dependency. Hint: if "
            "the git source is intended, declare it in "
            "claw.toml: " + name + " = { git = \"...\", tag = "
            "\"v" + entry.version + "\" } and run `paw fetch`; "
            "if the registry version is intended, the "
            "lockfile is stale -- run `paw fetch` to "
            "re-resolve it (the registry itself is staged, so "
            "a version-only dependency cannot be fetched "
            "yet).",
            span);
    } else if (entry.version != spec.version) {
        throwDiagnostic(importerPath, "module",
            "Version dependency '" + name + "' declares " +
            spec.version + " in claw.toml but paw.lock pins " +
            entry.version + "; the lockfile is stale. Hint: "
            "run `paw fetch` to re-resolve, or align the "
            "version in claw.toml with paw.lock.",
            span);
    }
    // Identity is validated even when the package is already
    // registered (a path declaration may have reached the
    // same folder first without the cache checks); the walk
    // itself is cached per root in validateCachePackage.
    auto [cacheRoot, config] =
        validateCachePackage(entry, importerPath, span);
    const auto byName = packageIndexByName.find(name);
    if (byName != packageIndexByName.end()) {
        if (project.packages[byName->second].root != cacheRoot) {
            throwDiagnostic(importerPath, "module",
                "Dependency '" + name + "' resolves to two "
                "different packages in one graph ('" +
                pathText(project.packages[byName->second].root) +
                "' and '" + pathText(cacheRoot) +
                "'); one name has one version in a graph. "
                "Hint: align the declarations, or rename one "
                "package.",
                span);
        }
        return byName->second;
    }
    if (!registerPackage) return 0;
    LoadedPackage package;
    package.name = name;
    package.root = cacheRoot;
    package.isLibrary = true;
    for (const auto& library : config.linkLibraries) {
        bool seen = false;
        for (const auto& existing : project.linkLibraries) {
            seen = seen || existing == library;
        }
        if (!seen) project.linkLibraries.push_back(library);
    }
    package.config = std::move(config);
    const size_t index = project.packages.size();
    project.packages.push_back(std::move(package));
    packageIndexByName[name] = index;
    packageIndexByRoot[pathText(cacheRoot)] = index;
    return index;
}

void ProjectLoader::validateRootLockedDependencies(
    const std::filesystem::path& root) {
    if (!project.config.has_value()) return;
    // Sorted for a deterministic first diagnostic.
    std::vector<std::string> names;
    for (const auto& [name, spec] : project.config->dependencies) {
        if (spec.path.empty()) names.push_back(name);
    }
    // A paw.lock beside the manifest is project state Paw
    // wrote for this graph (including git dependencies of
    // path dependencies, which only surface on import): if
    // it exists it must be a valid lock for a cached graph,
    // even when the root declares no locked dependency
    // itself. A malformed or half-cached lock is never
    // silently ignored; `paw fetch` rewrites it (an empty
    // graph locks zero packages).
    std::error_code ec;
    const bool lockExists = std::filesystem::exists(
        std::filesystem::symlink_status(root / "paw.lock", ec));
    if (names.empty() && !lockExists) return;
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        // Validate without registering: an unused declared
        // dependency must not pull its [link] libraries or
        // sources into the build (same rule as path deps).
        ensureLockedDependency(0, name, root / "claw.toml",
                                SourceSpan{}, false);
    }
    // The whole locked graph must be in the cache with its
    // locked identity, not only the direct dependencies:
    // `paw fetch` fills all of it, and a half-filled or
    // mismatched cache fails here by name instead of halfway
    // through a later import -- or never, when the mismatched
    // package is declared but not imported.
    const auto& entries = pawLock(root / "claw.toml", SourceSpan{});
    for (const auto& entry : entries) {
        validateCachePackage(entry, root / "claw.toml",
                             SourceSpan{});
    }
}

} // namespace claw::workspace
