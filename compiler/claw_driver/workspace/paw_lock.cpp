#include "claw_driver/workspace/workspace_internal.h"

#include <algorithm>
#include <cstdlib>
#include <system_error>
#include <utility>

// paw.lock + the Paw package cache, claw's read-only side of
// the package contract (ratified 2026-12-31):
//
// - Paw is the separate package manager. It edits the one
//   manifest (claw.toml; there is no paw.toml), writes
//   paw.lock beside it, and owns ~/.paw (PAW_HOME overrides).
// - claw never touches the network and never writes ~/.paw.
//   A version-only dependency resolves from paw.lock to the
//   immutable cache folder
//   $PAW_HOME/cache/packages/<name>-<version>-<sha256>/,
//   whose lib.cat gate is then loaded exactly like a path
//   dependency. A missing or invalid lockfile, lock entry or
//   cache package is a named diagnostic tutoring `paw fetch`;
//   it is never an opaque binding and never a silent download.
// - Folders are lazy: claw creates nothing under ~/.claw or
//   ~/.paw, at build time or otherwise.
//
// What claw verifies here is identity: the lock entry matches
// the manifest's exact version, the cache folder name carries
// the locked name/version/checksum, and the cached claw.toml
// agrees (name, version, entry = "lib.cat") with a root
// lib.cat present. Verifying that the cached *contents* hash
// to the locked SHA-256 is Paw's fetch-time job (the checksum
// algorithm over the package tree is defined with Paw's
// extraction rules); claw does not pretend to re-verify bytes
// it has no canonical tree hash for yet.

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
    if (source.rfind("git+", 0) != 0) return false;
    const size_t hash = source.rfind('#');
    if (hash == std::string::npos || hash <= 4) return false;
    if (!isLowerHex(source.substr(hash + 1), 40)) return false;
    for (const char ch : source) {
        if (ch == ' ' || ch == '\t' || ch == '"' || ch == '\'') {
            return false;
        }
    }
    return true;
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
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') return std::nullopt;
    return std::filesystem::path(value);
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
        throwDiagnostic(importerPath, "module",
            "This project declares a version dependency but has "
            "no paw.lock at '" + lockPath.string() +
            "'. claw build is offline and never downloads "
            "packages. Hint: run `paw fetch` in '" + root.string() +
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
            " Hint: paw.lock is written by Paw; run `paw fetch` "
            "to regenerate it instead of editing it by hand.",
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
            const auto it = std::find_if(
                entries.begin(), entries.end(),
                [&](const PawLockEntry& candidate) {
                    return candidate.name == depName;
                });
            if (it == entries.end() || it->version != depVersion) {
                fail(1, "package '" + entry.name +
                        "' depends on '" + dep +
                        "', which paw.lock does not lock at that "
                        "version; the lockfile must cover the "
                        "whole graph.");
            }
        }
    }
    project.pawLockPath = lockPath;
    pawLockEntries = std::move(entries);
    return *pawLockEntries;
}

size_t ProjectLoader::ensureVersionDependency(
    size_t importerPackage, const std::string& name,
    const std::filesystem::path& importerPath, SourceSpan span,
    bool registerPackage) {
    const auto& importer = project.packages[importerPackage];
    const DependencySpec spec =
        importer.config->dependencies.find(name)->second;
    if (!isExactVersion(spec.version)) {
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
    const auto entryIt = std::find_if(
        entries.begin(), entries.end(),
        [&](const PawLockEntry& entry) { return entry.name == name; });
    if (entryIt == entries.end()) {
        throwDiagnostic(importerPath, "module",
            "Version dependency '" + name + " " + spec.version +
            "' is not in paw.lock. claw build is offline and "
            "never downloads packages. Hint: run `paw fetch` "
            "(Paw resolves claw.toml, updates paw.lock and fills "
            "the package cache), then build again.",
            span);
    }
    const PawLockEntry entry = *entryIt;
    if (entry.version != spec.version) {
        throwDiagnostic(importerPath, "module",
            "Version dependency '" + name + "' declares " +
            spec.version + " in claw.toml but paw.lock pins " +
            entry.version + "; the lockfile is stale. Hint: "
            "run `paw fetch` to re-resolve, or align the "
            "version in claw.toml with paw.lock.",
            span);
    }
    const auto cacheRoot = normalizePath(
        pawHomeDir() / "cache" / "packages" /
        (entry.name + "-" + entry.version + "-" + entry.sha256));
    const auto byName = packageIndexByName.find(name);
    if (byName != packageIndexByName.end()) {
        if (project.packages[byName->second].root != cacheRoot) {
            throwDiagnostic(importerPath, "module",
                "Dependency '" + name + "' resolves to two "
                "different packages in one graph ('" +
                project.packages[byName->second].root.string() +
                "' and '" + cacheRoot.string() +
                "'); one name has one version in a graph. "
                "Hint: align the declarations, or rename one "
                "package.",
                span);
        }
        return byName->second;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(cacheRoot, ec) ||
        !hasProjectManifest(cacheRoot)) {
        throwDiagnostic(importerPath, "module",
            "Locked package '" + name + " " + entry.version +
            "' is not in the Paw cache at '" +
            cacheRoot.string() +
            "'. claw build is offline and never downloads "
            "packages. Hint: run `paw fetch` to fill the cache "
            "(PAW_HOME selects the cache home, default "
            "~/.paw), then build again.",
            span);
    }
    ProjectConfig config = loadProjectConfig(cacheRoot / "claw.toml");
    if (config.name != name || config.version != entry.version ||
        config.entry != "lib.cat") {
        throwDiagnostic(importerPath, "module",
            "Cached package at '" + cacheRoot.string() +
            "' does not match paw.lock: it declares name '" +
            config.name + "', version " + config.version +
            ", entry \"" + config.entry + "\", but the lock "
            "pins '" + name + " " + entry.version +
            "' as a library package. Hint: the cache is "
            "immutable; run `paw fetch` to restore it, or "
            "delete that cache folder and fetch again.",
            span);
    }
    if (!std::filesystem::is_regular_file(cacheRoot / "lib.cat", ec)) {
        throwDiagnostic(importerPath, "module",
            "Cached package '" + name + "' at '" +
            cacheRoot.string() +
            "' has no root lib.cat. Hint: run `paw fetch` to "
            "restore the cache package.",
            span);
    }
    // The cached manifest's own version dependencies must be
    // exactly the locked graph edges: a cache package that
    // declares more (or different) version dependencies than
    // paw.lock covers is not the locked package.
    std::vector<std::string> declared;
    for (const auto& [depName, depSpec] : config.dependencies) {
        if (depSpec.path.empty()) {
            declared.push_back(depName + " " + depSpec.version);
        }
    }
    std::sort(declared.begin(), declared.end());
    if (declared != entry.dependencies) {
        throwDiagnostic(importerPath, "module",
            "Cached package '" + name +
            "' declares version dependencies that paw.lock "
            "does not cover for it; the lockfile must cover "
            "the whole graph. Hint: run `paw fetch` to "
            "re-resolve and restore the cache.",
            span);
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
    packageIndexByRoot[cacheRoot.string()] = index;
    return index;
}

void ProjectLoader::validateRootVersionDependencies(
    const std::filesystem::path& root) {
    if (!project.config.has_value()) return;
    // Sorted for a deterministic first diagnostic.
    std::vector<std::string> names;
    for (const auto& [name, spec] : project.config->dependencies) {
        if (spec.path.empty()) names.push_back(name);
    }
    if (names.empty()) return;
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        // Validate without registering: an unused declared
        // dependency must not pull its [link] libraries or
        // sources into the build (same rule as path deps).
        ensureVersionDependency(0, name, root / "claw.toml",
                                SourceSpan{}, false);
    }
    // The whole locked graph must be in the cache, not only
    // the direct dependencies: `paw fetch` fills all of it,
    // and a half-filled cache fails here by name instead of
    // halfway through a later import.
    const auto& entries = pawLock(root / "claw.toml", SourceSpan{});
    for (const auto& entry : entries) {
        const auto cacheRoot = normalizePath(
            pawHomeDir() / "cache" / "packages" /
            (entry.name + "-" + entry.version + "-" +
             entry.sha256));
        std::error_code ec;
        if (!std::filesystem::is_directory(cacheRoot, ec) ||
            !hasProjectManifest(cacheRoot)) {
            throwDiagnostic(root / "claw.toml", "module",
                "Locked package '" + entry.name + " " +
                entry.version +
                "' is not in the Paw cache at '" +
                cacheRoot.string() +
                "'. claw build is offline and never downloads "
                "packages. Hint: run `paw fetch` to fill the "
                "cache (PAW_HOME selects the cache home, "
                "default ~/.paw), then build again.");
        }
    }
}

} // namespace claw::workspace
