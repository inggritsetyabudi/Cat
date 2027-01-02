#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <cstdint>
#include <mach-o/dyld.h>
#elif defined(__unix__)
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

std::vector<std::string> ProjectLoader::splitModulePath(const std::string& modulePath) const {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= modulePath.size()) {
        const size_t dot = modulePath.find('.', start);
        const size_t end = dot == std::string::npos ? modulePath.size() : dot;
        parts.push_back(modulePath.substr(start, end - start));
        if (dot == std::string::npos) {
            break;
        }
        start = dot + 1;
    }
    return parts;
}

bool ProjectLoader::isExternalRoot(const std::vector<std::string>& segments) const {
    if (segments.empty()) {
        return false;
    }
    // Only `sys` stays an opaque staged root. A declared
    // dependency is never opaque: a path dependency resolves
    // to its lib.cat gate, and a version-only dependency
    // resolves through paw.lock + the Paw cache or fails
    // with the `paw fetch` tutor (paw_lock.cpp).
    return segments.front() == "sys";
}

bool ProjectLoader::isStdlibRoot(const std::vector<std::string>& segments) const {
    if (segments.empty()) {
        return false;
    }
    const std::string& root = segments.front();
    return root == "std" || root == "core";
}

namespace {

// Directory of the running compiler executable, for the
// beside-the-executable stdlib roots below. Each OS names it
// differently and none of the forms is interchangeable:
// Linux resolves /proc/self/exe, macOS has no /proc and
// needs _NSGetExecutablePath, Windows needs
// GetModuleFileNameW (the wide form, so a non-ASCII install
// path survives). Before i74 only the Linux form existed
// behind a unix-or-Apple guard, so on macOS and Windows the
// beside-the-executable roots silently never appeared and a
// portable layout could not find its own stdlib. The result
// is canonicalized when the OS hands back a symlinked or
// relative spelling (macOS may), so the roots name the real
// toolchain folder; failure is nullopt, never a guess, and
// the CLAW_HOME roots below still apply. Not live-proven
// off GNU/Linux x86_64 (platform-expansion.md stage (a)).
std::optional<std::filesystem::path> executableDir() {
    std::optional<std::filesystem::path> exe;
#if defined(_WIN32)
    std::vector<wchar_t> buffer(1024);
    for (;;) {
        const DWORD length = ::GetModuleFileNameW(
            nullptr, buffer.data(),
            static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return std::nullopt;
        }
        if (length < buffer.size()) {
            exe = std::filesystem::path(
                std::wstring(buffer.data(), length));
            break;
        }
        if (buffer.size() >= 32768) {
            return std::nullopt;
        }
        buffer.resize(buffer.size() * 2);
    }
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    (void)::_NSGetExecutablePath(nullptr, &size);
    if (size == 0) {
        return std::nullopt;
    }
    std::vector<char> buffer(size);
    if (::_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return std::nullopt;
    }
    exe = std::filesystem::path(buffer.data());
#elif defined(__unix__)
    std::vector<char> buffer(PATH_MAX);
    for (;;) {
        const ssize_t length = ::readlink(
            "/proc/self/exe", buffer.data(), buffer.size());
        if (length <= 0) {
            return std::nullopt;
        }
        if (static_cast<size_t>(length) < buffer.size()) {
            exe = std::filesystem::path(
                std::string(buffer.data(),
                            static_cast<size_t>(length)));
            break;
        }
        // Exactly full may be truncated; grow and retry
        // instead of trusting a cut-off path.
        if (buffer.size() >= 32768) {
            return std::nullopt;
        }
        buffer.resize(buffer.size() * 2);
    }
#else
    return std::nullopt;
#endif
    std::error_code ec;
    const auto canonical =
        std::filesystem::canonical(*exe, ec);
    const auto& resolved = ec ? *exe : canonical;
    const auto dir = resolved.parent_path();
    if (dir.empty()) {
        return std::nullopt;
    }
    return dir;
}

} // namespace

// Where the bundled stdlib package tree lives, most specific first
// (ratified installed layout, 2026-12-31):
//   1. CLAW_STDLIB_DIR, the explicit override (packaging and
//      tests). When set it is the only root searched, so a
//      wrong override fails by name instead of silently
//      falling back to a different stdlib.
//   2. Beside the compiler executable: `stdlib/` next to
//      `claw` or one level above it. This is the portable
//      tarball form, a dev build directory inside the repo
//      (`build-*/claw` -> `../stdlib`), and the installed
//      toolchain form, where the real compiler sits in
//      ~/.claw/toolchains/<version>-<triple>/bin/ with the
//      stdlib in ../stdlib -- the stdlib is part of the
//      compiler and versioned with it, never shared.
//   3. The selected toolchain under CLAW_HOME (default
//      ~/.claw): toolchains/$CLAW_TOOLCHAIN/stdlib when
//      CLAW_TOOLCHAIN names one, else the
//      `default-toolchain` of $CLAW_HOME/config.toml, else
//      the only installed toolchain that ships a stdlib.
//      This covers a shim or a copied binary outside its
//      toolchain folder. Several toolchains with no
//      selection resolve to none of them: guessing a version
//      would drift the stdlib from the compiler.
// The working directory and the project tree are deliberately
// not searched: a project folder named `stdlib/` or `std/`
// must not shadow the library the compiler ships. Nothing is
// created here; ~/.claw folders are lazy and installer-owned.
std::vector<std::filesystem::path> ProjectLoader::stdlibSearchRoots() const {
    std::vector<std::filesystem::path> roots;
#if defined(_WIN32)
    // Wide environment: getenv is ANSI-codepage text, so a
    // stdlib override under a non-ASCII folder named a path
    // that does not exist.
    if (const wchar_t* env = _wgetenv(L"CLAW_STDLIB_DIR");
        env != nullptr && *env != L'\0') {
        roots.push_back(
            normalizePath(std::filesystem::path(env)));
        return roots;
    }
#else
    if (const char* env = std::getenv("CLAW_STDLIB_DIR");
        env != nullptr && *env != '\0') {
        roots.push_back(normalizePath(pathFromUtf8(env)));
        return roots;
    }
#endif
    if (const auto exeDir = executableDir()) {
        roots.push_back(normalizePath(*exeDir / "stdlib"));
        roots.push_back(normalizePath(*exeDir / ".." / "stdlib"));
    }
    const auto toolchains = clawHomeDir() / "toolchains";
    std::error_code ec;
    auto addToolchain = [&](const std::string& name) {
        if (name.empty() ||
            name.find('/') != std::string::npos ||
            name.find("\\") != std::string::npos ||
            name == "." || name == "..") {
            return;
        }
        roots.push_back(normalizePath(
            toolchains / name / "stdlib"));
    };
    if (const char* env = std::getenv("CLAW_TOOLCHAIN");
        env != nullptr && *env != '\0') {
        addToolchain(env);
        return roots;
    }
    // config.toml `default-toolchain = "<version>-<triple>"`:
    // one key is read, the rest of the file is the installer's
    // and shim's business, not the loader's.
    {
        std::error_code fileEc;
        const auto configPath = clawHomeDir() / "config.toml";
        std::ifstream configFile(configPath, std::ios::binary);
        if (configFile) {
            std::stringstream buffer;
            buffer << configFile.rdbuf();
            const std::string text = buffer.str();
            size_t start = 0;
            while (start <= text.size()) {
                const size_t newline = text.find('\n', start);
                std::string line = text.substr(
                    start, newline == std::string::npos
                               ? std::string::npos
                               : newline - start);
                start = newline == std::string::npos
                            ? text.size() + 1
                            : newline + 1;
                const size_t first =
                    line.find_first_not_of(" \t\r");
                if (first == std::string::npos) continue;
                line = line.substr(first);
                const std::string key = "default-toolchain";
                if (line.rfind(key, 0) != 0) continue;
                // The key must end here: a different key that
                // merely starts with it (default-toolchain-foo)
                // is not the selection.
                if (line.size() > key.size() &&
                    line[key.size()] != ' ' &&
                    line[key.size()] != '\t' &&
                    line[key.size()] != '=') {
                    continue;
                }
                const size_t equalPos = line.find('=', key.size());
                if (equalPos == std::string::npos) continue;
                const size_t open = line.find('"', equalPos);
                const size_t close = open == std::string::npos
                    ? std::string::npos
                    : line.find('"', open + 1);
                if (close == std::string::npos) continue;
                addToolchain(line.substr(open + 1,
                                         close - open - 1));
                return roots;
            }
        }
    }
    std::vector<std::string> installed;
    for (const auto& entry :
         std::filesystem::directory_iterator(toolchains, ec)) {
        std::error_code entryEc;
        if (entry.is_directory(entryEc) &&
            std::filesystem::is_directory(
                entry.path() / "stdlib", entryEc)) {
            installed.push_back(entry.path().filename().string());
        }
    }
    std::sort(installed.begin(), installed.end());
    if (installed.size() == 1) {
        addToolchain(installed.front());
    }
    return roots;
}

bool ProjectLoader::isStdlibPackage(size_t index) const {
    if (stdlibPackageIndex.has_value() &&
        *stdlibPackageIndex == index) {
        return true;
    }
    // Contributor form: the stdlib tree itself is the root
    // project (`claw check stdlib/`). It is a library
    // package named `std`; its internal `std.*` imports are
    // package-relative, never a second bundled copy. An
    // application named `std` is not this: importing `std.*`
    // there hits the reserved-name diagnostic in
    // ensureStdlibPackage.
    return index == 0 && project.isLibrary &&
           project.config.has_value() &&
           project.config->name == "std";
}

size_t ProjectLoader::ensureStdlibPackage(
    const std::filesystem::path& importerPath, SourceSpan span,
    const std::string& importLabel) {
    if (stdlibPackageIndex.has_value()) {
        return *stdlibPackageIndex;
    }
    const auto roots = stdlibSearchRoots();
    auto searchedText = [&]() {
        std::string searched;
        for (const auto& root : roots) {
            if (!searched.empty()) searched += ", ";
            searched += "'" + root.string() + "'";
        }
        return searched.empty()
            ? std::string("no stdlib location (set CLAW_STDLIB_DIR)")
            : searched;
    };
    // The first search root holding a manifest is the
    // package. A root that exists without one is a broken
    // or pre-package stdlib tree, not a reason to fall
    // through to a different copy: compiler and stdlib
    // versions must never drift silently.
    std::optional<std::filesystem::path> packageRoot;
    for (const auto& root : roots) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(root / "claw.toml", ec)) {
            packageRoot = root;
            break;
        }
        if (std::filesystem::is_directory(root, ec)) {
            throwDiagnostic(importerPath, "module",
                "Unable to resolve standard library module '" +
                importLabel + "': the stdlib tree at '" +
                root.string() + "' is not the official `std` "
                "package (no claw.toml there). Hint: the stdlib "
                "ships as a library package (claw.toml + root "
                "lib.cat re-exporting the public modules) inside "
                "the toolchain folder; reinstall the toolchain, "
                "or point CLAW_STDLIB_DIR at a stdlib package "
                "tree. Searched: " + searchedText() + ".",
                span);
        }
    }
    if (!packageRoot.has_value()) {
        throwDiagnostic(importerPath, "module",
            "Unable to resolve standard library module '" +
            importLabel + "'. Hint: no stdlib package was "
            "found (searched " + searchedText() + "); the "
            "stdlib ships inside the toolchain folder under "
            "~/.claw beside the compiler, or set "
            "CLAW_STDLIB_DIR to a stdlib package tree. A "
            "project folder named 'std/' does not shadow the "
            "bundled library.",
            span);
    }
    const auto root = normalizePath(*packageRoot);
    // The reserved name in the graph: a root project (or,
    // defensively, any already-registered package) named
    // `std` at a different root cannot also import the
    // bundled package -- one name means one package.
    if (const auto byName = packageIndexByName.find("std");
        byName != packageIndexByName.end()) {
        if (project.packages[byName->second].root == root) {
            stdlibPackageIndex = byName->second;
            return byName->second;
        }
        throwDiagnostic(importerPath, "module",
            "'std' is the reserved name of the bundled "
            "standard library package and cannot be shadowed "
            "by this project. Hint: rename the project in "
            "claw.toml (project.name) to a plain lowercase "
            "identifier; `import std.*` always names the "
            "stdlib package shipped with the compiler.",
            span);
    }
    if (const auto byRoot = packageIndexByRoot.find(pathText(root));
        byRoot != packageIndexByRoot.end()) {
        throwDiagnostic(importerPath, "module",
            "The stdlib package at '" + root.string() +
            "' is already in the graph as '" +
            project.packages[byRoot->second].name +
            "'; one package has one name in a graph. Hint: "
            "declare it under that name everywhere, or import "
            "it as `std.*`.",
            span);
    }
    ProjectConfig config = loadProjectConfig(root / "claw.toml");
    if (config.name != "std") {
        throwDiagnostic(importerPath, "module",
            "The stdlib tree at '" + root.string() +
            "' declares project.name = \"" + config.name +
            "\"; the bundled standard library package is "
            "named `std`. Hint: fix stdlib/claw.toml, or "
            "point CLAW_STDLIB_DIR at the real stdlib package.",
            span);
    }
    if (config.entry != "lib.cat") {
        throwDiagnostic(importerPath, "module",
            "The stdlib package at '" + root.string() +
            "' is not a library package (entry is not "
            "\"lib.cat\"). Hint: in '" + root.string() +
            "/claw.toml' set entry = \"lib.cat\"; root lib.cat "
            "is the public API gate re-exporting the public "
            "`std.*` modules.",
            span);
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(root / "lib.cat", ec)) {
        throwDiagnostic(importerPath, "module",
            "The stdlib package at '" + root.string() +
            "' has no root lib.cat. Hint: create lib.cat "
            "there; its `share import` re-exports are the "
            "public `std.*` modules, exactly like any "
            "library package gate.",
            span);
    }
    LoadedPackage package;
    package.name = "std";
    package.root = root;
    package.isLibrary = true;
    for (const auto& library : config.linkLibraries) {
        bool seen = false;
        for (const auto& existing : project.linkLibraries)
            seen = seen || existing == library;
        if (!seen) project.linkLibraries.push_back(library);
    }
    package.config = std::move(config);
    const size_t index = project.packages.size();
    project.packages.push_back(std::move(package));
    packageIndexByName["std"] = index;
    packageIndexByRoot[pathText(root)] = index;
    stdlibPackageIndex = index;
    return index;
}

bool ProjectLoader::isWorkspaceEntrySource(const std::filesystem::path& path) const {
    if (!project.structuredPackage) {
        return false;
    }
    return normalizePath(path) == normalizePath(project.packageRoot / "main.cat");
}

bool ProjectLoader::refersToWorkspaceEntryModule(const std::vector<std::string>& segments) const {
    return project.structuredPackage && segments.size() == 1 && segments.front() == "main";
}

std::optional<std::filesystem::path> ProjectLoader::tryResolveNamespaceDir(const std::vector<std::string>& segments) {
    auto currentDir = project.packageRoot;
    for (const auto& segment : segments) {
        const auto candidateDir = normalizePath(currentDir / segment);
        if (!std::filesystem::exists(candidateDir) || !std::filesystem::is_directory(candidateDir)) {
            return std::nullopt;
        }
        currentDir = candidateDir;
    }
    return normalizePath(currentDir);
}

std::optional<std::filesystem::path> ProjectLoader::tryResolveModuleFile(const std::vector<std::string>& segments) {
    if (segments.empty()) {
        return std::nullopt;
    }

    std::vector<std::string> parentSegments;
    if (segments.size() > 1) {
        parentSegments.assign(segments.begin(), segments.end() - 1);
    }

    auto parentDir = parentSegments.empty()
        ? std::optional<std::filesystem::path>(project.packageRoot)
        : tryResolveNamespaceDir(parentSegments);
    if (!parentDir.has_value()) {
        return std::nullopt;
    }

    const auto candidate = normalizePath(parentDir.value() / (segments.back() + ".cat"));
    if (!std::filesystem::exists(candidate) || !std::filesystem::is_regular_file(candidate)) {
        return std::nullopt;
    }
    if (isWorkspaceEntrySource(candidate)) {
        return std::nullopt;
    }
    return candidate;
}

std::filesystem::path ProjectLoader::resolveSiblingModule(
    const std::filesystem::path& importerPath,
    const std::string& name,
    SourceSpan span) {
    if (!hasLowercaseInitial(name)) {
        throwDiagnostic(
            importerPath,
            "module",
            "Module name '" + name + "' must start with a lowercase letter.",
            span);
    }
    const auto candidate = normalizePath(importerPath.parent_path() / (name + ".cat"));
    if (!std::filesystem::exists(candidate) || !std::filesystem::is_regular_file(candidate)) {
        throwDiagnostic(
            importerPath,
            "module",
            "Unable to resolve sibling module '" + name + "' via super import.",
            span);
    }
    if (isWorkspaceEntrySource(candidate)) {
        throwDiagnostic(
            importerPath,
            "module",
            "Workspace entry 'main.cat' cannot be imported or used as a module.",
            span);
    }
    return candidate;
}

void ProjectLoader::validateModulePath(
    LoadedUnit& unit, const std::string& moduleNameOverride) const {
    if (!unit.ast) {
        return;
    }
    // A bundled stdlib unit lives outside the project root,
    // so its module name is the import path that resolved it
    // (`std.string`), not a path relative to the package.
    if (!moduleNameOverride.empty()) {
        unit.ast->name = moduleNameOverride;
        return;
    }

    const auto relative = unit.path.lexically_relative(project.packageRoot);
    std::filesystem::path expectedPath = relative;
    expectedPath.replace_extension();

    std::string expectedModule;
    for (const auto& part : expectedPath) {
        const std::string segment = part.string();
        if (segment == ".") {
            continue;
        }
        if (!hasLowercaseInitial(segment)) {
            throwDiagnostic(
                unit.path,
                "module",
                "Module name segment '" + segment + "' must start with a lowercase letter. Hint: module segments name files and folders and are lowercase, for example `src/math.cat` is module `src.math`; rename the file or folder to a lowercase name.");
        }
        // One segment names one file or folder, spelled as a
        // plain lowercase identifier. A dotted file name such
        // as a.b.cat would otherwise claim module path a.b,
        // the same path a/b.cat produces, and a hyphenated or
        // spaced name is a module path no import can spell.
        // Standalone single files keep their file stem as
        // their name and are not module paths in a package.
        if (project.structuredPackage) {
            bool plainSegment = true;
            for (const char ch : segment) {
                const bool ok = (ch >= 'a' && ch <= 'z') ||
                                (ch >= '0' && ch <= '9') ||
                                ch == '_';
                plainSegment = plainSegment && ok;
            }
            if (!plainSegment) {
                throwDiagnostic(
                    unit.path, "module",
                    "Module name segment '" + segment +
                    "' in '" + unit.path.string() +
                    "' is not a plain lowercase identifier; "
                    "each module path segment names one file "
                    "or folder, and dots separate segments. "
                    "Hint: rename it to lowercase letters, "
                    "digits and underscores only -- for "
                    "example `a.b.cat` becomes `a/b.cat` for "
                    "module `a.b`, and `my-mod.cat` becomes "
                    "`my_mod.cat`.");
            }
        }
        if (!expectedModule.empty()) {
            expectedModule += ".";
        }
        expectedModule += segment;
    }

    if (unit.ast->name.empty()) {
        unit.ast->name = expectedModule;
        return;
    }
    if (project.structuredPackage && unit.ast->name != expectedModule) {
        throwDiagnostic(
            unit.path,
            "module",
            "Module path mismatch: expected '" + expectedModule + "', got '" + unit.ast->name + "'.",
            unit.ast->span);
    }
}

namespace {

// Identity of the real file behind a path: device + inode
// where the platform exposes it, so a symlinked or
// hard-linked alias of one file is recognised as that file
// however it is spelled; the canonical path elsewhere.
std::string fileIdentityOf(const std::filesystem::path& path) {
#if defined(__unix__) || defined(__APPLE__)
    struct stat info {};
    if (::stat(path.c_str(), &info) == 0) {
        return "inode:" +
               std::to_string(static_cast<unsigned long long>(
                   info.st_dev)) +
               ":" +
               std::to_string(static_cast<unsigned long long>(
                   info.st_ino));
    }
#endif
    std::error_code ec;
    const auto canonical = std::filesystem::canonical(path, ec);
    return "path:" + (ec ? path : canonical).string();
}

// Does this folder hold module files (at any depth)? A
// folder of plain assets claims no module path; a folder
// holding .cat files is the namespace for the modules
// under it. Links are not followed: a symlinked folder is
// an alias, handled by the file-identity check when a
// module actually loads through it.
bool folderHoldsModuleFiles(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return false;
    size_t scanned = 0;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(dir, ec)) {
        if (++scanned > 100000) break;
        std::error_code entryEc;
        if (entry.is_regular_file(entryEc) &&
            entry.path().extension() == ".cat") {
            return true;
        }
    }
    return false;
}

std::string dottedModulePath(const std::filesystem::path& relative) {
    std::string label;
    for (const auto& part : relative) {
        if (!label.empty()) label += ".";
        label += part.string();
    }
    return label;
}

} // namespace

std::optional<size_t> ProjectLoader::checkModuleIdentity(
    const LoadedUnit& unit, size_t packageIndex) {
    if (!unit.ast || unit.ast->name.empty()) {
        return std::nullopt;
    }
    const std::string moduleName = unit.ast->name;
    // File/folder form, inside the unit's own package:
    // math.cat and math/sub.cat both claim module path
    // `math` (the file is that module, the folder is its
    // namespace), so whichever side loads first names both
    // paths instead of silently shadowing the other form.
    // Units outside their package root (the bundled stdlib)
    // are not part of the package's module tree.
    if (project.structuredPackage &&
        packageIndex < project.packages.size() &&
        !project.packages[packageIndex].root.empty()) {
        const auto& packageRoot =
            project.packages[packageIndex].root;
        const auto relative =
            unit.path.lexically_relative(packageRoot);
        const bool insidePackage =
            !relative.empty() &&
            relative.begin()->string() != "..";
        if (insidePackage) {
            std::vector<std::filesystem::path> parts;
            for (const auto& part : relative) parts.push_back(part);
            std::filesystem::path prefix;
            for (size_t i = 0; i + 1 < parts.size(); ++i) {
                prefix /= parts[i];
                const auto fileForm =
                    packageRoot / (prefix.string() + ".cat");
                std::error_code ec;
                if (std::filesystem::is_regular_file(fileForm, ec)) {
                    throwDiagnostic(unit.path, "module",
                        "Module path '" +
                        dottedModulePath(prefix) +
                        "' is produced by both the file '" +
                        fileForm.string() + "' and the folder '" +
                        (packageRoot / prefix).string() +
                        "' in one package; one module path must "
                        "mean one thing. Hint: rename the file "
                        "or the folder, or move the folder's "
                        "modules under a different name, so each "
                        "module path has exactly one form.");
                }
            }
            auto folderForm = unit.path;
            folderForm.replace_extension();
            if (folderHoldsModuleFiles(folderForm)) {
                auto relativeFolder = relative;
                relativeFolder.replace_extension();
                throwDiagnostic(unit.path, "module",
                    "Module path '" +
                    dottedModulePath(relativeFolder) +
                    "' is produced by both the file '" +
                    unit.path.string() + "' and the folder '" +
                    folderForm.string() +
                    "' in one package; one module path must "
                    "mean one thing. Hint: rename the file or "
                    "the folder, or move the folder's modules "
                    "under a different name, so each module "
                    "path has exactly one form.");
            }
        }
    }
    const std::string fileIdentity = fileIdentityOf(unit.path);
    const auto byName = moduleIdentityByName.find(moduleName);
    if (byName != moduleIdentityByName.end()) {
        if (byName->second.fileIdentity == fileIdentity) {
            return byName->second.unitIndex;
        }
        throwDiagnostic(unit.path, "module",
            "Module path '" + moduleName +
            "' is produced by two files in one graph: '" +
            byName->second.path.string() + "' and '" +
            unit.path.string() +
            "'; one module path must mean one file, or the "
            "types and functions of the two files would share "
            "one identity. Hint: rename one file or folder "
            "so each module path is unique -- a library "
            "package's lib.cat gate already is the module "
            "named by project.name, and a project folder "
            "named 'std/' does not replace the bundled "
            "standard library (reach it explicitly as "
            "`work.std...` only when the bundled module is "
            "not also loaded).");
    }
    const auto byFile = moduleIdentityByFile.find(fileIdentity);
    if (byFile != moduleIdentityByFile.end()) {
        throwDiagnostic(unit.path, "module",
            "File '" + byFile->second.path.string() +
            "' would load as two modules, '" +
            byFile->second.moduleName + "' and '" + moduleName +
            "' (also reached as '" + unit.path.string() +
            "'); one file must have one module path, or its "
            "types would split into two identities that look "
            "identical. Hint: remove the link or alias and "
            "import the module by one path only.");
    }
    ModuleIdentity identity;
    identity.moduleName = moduleName;
    identity.path = unit.path;
    identity.fileIdentity = fileIdentity;
    identity.unitIndex = project.units.size();
    moduleIdentityByName.emplace(moduleName, identity);
    moduleIdentityByFile.emplace(fileIdentity, std::move(identity));
    return std::nullopt;
}

} // namespace claw::workspace
