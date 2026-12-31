#pragma once

#include "claw_semantic/type_checking/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace claw::frontend {
struct ModuleDecl;
}

namespace claw::workspace {

using claw::frontend::Diagnostic;
using claw::frontend::ImportedBinding;
using ModuleDecl = claw::frontend::ModuleDecl;
using claw::frontend::SourceSpan;
using claw::frontend::TargetSpec;

struct LoadedUnit {
    std::filesystem::path path;
    std::string source;
    std::unique_ptr<ModuleDecl> ast;
    std::vector<ImportedBinding> importedBindings;
    // Owning package (index into LoadedProject::packages);
    // 0 is the root project / standalone file.
    size_t packageIndex = 0;
    // Portable identity for fingerprints: package-relative
    // path, prefixed with the dependency name for path
    // dependency units (never an absolute checkout path).
    std::string logicalPath;
    // True for a package root lib.cat (the API gate).
    bool isLibraryRoot = false;
};

struct DependencySpec {
    // Exactly one source (ratified 2026-12-31): a local
    // `path`, a registry `version`, or a `git` URL pinned by
    // exactly one of `tag` / `rev` (never a branch). `version`
    // may accompany `path` as an assertion only. Locked
    // dependencies (registry and git forms) resolve through
    // paw.lock + the Paw cache, offline; see paw_lock.cpp.
    std::string version;
    // Path dependency root as written, relative to the
    // declaring manifest's folder; empty for a locked
    // dependency.
    std::string path;
    std::string git;
    std::string tag;
    std::string rev;
};

struct ProjectConfig {
    std::filesystem::path path;
    std::string name;
    std::string version;
    std::string edition;
    std::string license;
    std::string entry;
    // Dependency name -> version. claw.toml holds project and
    // dependency configuration plus linking options; foreign
    // signatures live only in code, in `foreign c { ... }`
    // blocks (PRD section 22.6).
    std::unordered_map<std::string, DependencySpec> dependencies;
    // `[link] libraries = [...]` (ratified design decision, 2026-12-26): bare
    // library names in written order, duplicates removed
    // keeping the first occurrence. Each becomes one `-l<name>`
    // argv entry after the program object on the LLD link line.
    std::vector<std::string> linkLibraries;
};

// One [[package]] entry of paw.lock (format version 1, written
// by Paw, read-only for claw): the exact version, source and
// SHA-256 checksum of one locked package, plus its locked
// dependencies as "name version" pairs. Entries are sorted by
// name in the file; the parser rejects any other order so the
// lockfile stays deterministic and diff-stable.
struct PawLockEntry {
    std::string name;
    std::string version;
    // "registry", or "git+<url>#<40-hex revision>".
    std::string source;
    // 64 lowercase hex digits.
    std::string sha256;
    std::vector<std::string> dependencies;
};

struct LoadedPackage {
    std::string name;
    std::filesystem::path root;
    std::optional<ProjectConfig> config;
    bool isLibrary = false;
};

struct LoadedProject {
    std::filesystem::path packageRoot;
    std::filesystem::path inputPath;
    std::optional<std::filesystem::path> configPath;
    // paw.lock beside claw.toml, set when the project declares
    // a version dependency and the lockfile validated; the
    // build fingerprint hashes it like the manifest.
    std::optional<std::filesystem::path> pawLockPath;
    std::optional<ProjectConfig> config;
    TargetSpec target;
    // True exactly for a claw.toml project (folder, claw.toml,
    // root main.cat, or a module file inside the project);
    // false for a standalone single .cat file.
    bool structuredPackage = false;
    // Root project is a library package (entry = "lib.cat").
    bool isLibrary = false;
    size_t entryIndex = 0;
    std::vector<LoadedUnit> units;
    // packages[0] is the root project; path dependencies
    // follow in registration order.
    std::vector<LoadedPackage> packages;
    // [link] libraries aggregated over loaded packages,
    // root first, duplicates removed keeping first use.
    std::vector<std::string> linkLibraries;
};

class ProjectLoader {
public:
    LoadedProject load(const std::filesystem::path& inputPath);

private:
    struct ExportSummary {
        std::unordered_map<std::string, ImportedBinding> sharedItems;
    };

    LoadedProject project;
    std::unordered_map<std::string, size_t> unitIndexByPath;
    std::unordered_map<std::string, ExportSummary> exportCache;
    std::unordered_set<std::string> loadStack;
    std::unordered_map<std::string, size_t> packageIndexByName;
    std::unordered_map<std::string, size_t> packageIndexByRoot;
    // Parsed paw.lock of the root project (loaded lazily on the
    // first version dependency, then cached for the load).
    std::optional<std::vector<PawLockEntry>> pawLockEntries;
    // Cache package roots whose identity (manifest, lib.cat,
    // locked edges, no links out of the cache) already
    // validated in this load, so a diamond graph walks each
    // immutable package once.
    std::unordered_set<std::string> validatedCacheRoots;

    std::filesystem::path normalizePath(const std::filesystem::path& path) const;
    // A project is exactly a folder containing claw.toml (see
    // workspace_paths.cpp); findProjectRoot returns the nearest
    // such ancestor, so a nested project is its own root.
    bool hasProjectManifest(const std::filesystem::path& dir) const;
    std::optional<std::filesystem::path> findProjectRoot(const std::filesystem::path& startDir) const;
    [[noreturn]] void throwFolderWithoutManifest(const std::filesystem::path& dir) const;
    std::string readFileText(const std::filesystem::path& path) const;
    ProjectConfig loadProjectConfig(const std::filesystem::path& path) const;
    std::unique_ptr<ModuleDecl> parseSourceFile(const std::filesystem::path& path, const std::string& source) const;
    void validateModulePath(LoadedUnit& unit,
                            const std::string& moduleNameOverride = {}) const;
    ExportSummary buildExportSummary(const LoadedUnit& unit);
    size_t loadUnitRecursive(const std::filesystem::path& sourcePath,
                             const std::string& moduleNameOverride = {},
                             size_t packageIndex = 0,
                             bool isLibraryRoot = false);
    // Resolve (registering on first use) the path dependency
    // `name` declared by package `importerPackage`; returns
    // its package index. Named diagnostics on a missing
    // folder/manifest/lib.cat, an app target, a name or
    // version mismatch, or a graph conflict (one name, one
    // root, one version per graph).
    size_t ensurePathDependency(size_t importerPackage,
                                const std::string& name,
                                const std::filesystem::path& importerPath,
                                SourceSpan span);
    // Resolve (registering on first use) the locked
    // dependency `name` (registry version or git pin) declared
    // by package `importerPackage`
    // through the root project's paw.lock and the immutable
    // Paw package cache ($PAW_HOME/cache/packages, default
    // ~/.paw/...). claw is offline: a missing/invalid lockfile
    // or cache package is a named diagnostic tutoring
    // `paw fetch`, never a download and never an opaque
    // binding. See paw_lock.cpp.
    size_t ensureLockedDependency(size_t importerPackage,
                                   const std::string& name,
                                   const std::filesystem::path& importerPath,
                                   SourceSpan span,
                                   bool registerPackage = true);
    // Validate every locked dependency the root manifest
    // declares (lock entry + cache package present) before the
    // entry unit loads, so a declared-but-unimported locked
    // dependency cannot silently drift from paw.lock.
    void validateRootLockedDependencies(
        const std::filesystem::path& root);
    // paw.lock entries of the root project, parsed and
    // validated on first use and cached; a missing lockfile
    // is the `paw fetch` tutor at the import site.
    const std::vector<PawLockEntry>& pawLock(
        const std::filesystem::path& importerPath, SourceSpan span);
    // Validate one locked cache package's identity against
    // its lock entry and return its root + manifest. Every
    // locked entry is validated, imported or not: presence
    // alone does not prove the folder is the locked package.
    std::pair<std::filesystem::path, ProjectConfig>
    validateCachePackage(const PawLockEntry& entry,
                         const std::filesystem::path& importerPath,
                         SourceSpan span);
    std::vector<ImportedBinding> resolveImports(const LoadedUnit& unit);

    std::filesystem::path resolveWorkspaceEntryPath(const std::filesystem::path& workspaceRoot) const;
    std::optional<std::filesystem::path> tryResolveModuleFile(const std::vector<std::string>& segments);
    std::optional<std::filesystem::path> tryResolveNamespaceDir(const std::vector<std::string>& segments);
    std::filesystem::path resolveSiblingModule(const std::filesystem::path& importerPath, const std::string& name, SourceSpan span = {});
    std::vector<std::string> splitModulePath(const std::string& modulePath) const;
    bool isExternalRoot(const std::vector<std::string>& segments) const;
    // The bundled standard library (written in Cat under the
    // repo `stdlib/` tree) owns the `std` and `core` import
    // roots: `import std.string.{ StringBuilder }` resolves
    // to `<stdlib>/std/string.cat` beside the compiler, in
    // single-file mode and in a project alike. A project
    // folder named `std/` does not shadow the bundled tree.
    bool isStdlibRoot(const std::vector<std::string>& segments) const;
    std::vector<std::filesystem::path> stdlibSearchRoots() const;
    std::optional<std::filesystem::path> tryResolveStdlibModuleFile(
        const std::vector<std::string>& segments);
    std::optional<std::filesystem::path> tryResolveStdlibNamespaceDir(
        const std::vector<std::string>& segments);
    bool isWorkspaceEntrySource(const std::filesystem::path& path) const;
    bool refersToWorkspaceEntryModule(const std::vector<std::string>& segments) const;
    [[noreturn]] void throwDiagnostic(
        const std::filesystem::path& path,
        const std::string& stage,
        const std::string& message,
        SourceSpan span = {}) const;
    [[noreturn]] void throwDiagnostics(std::vector<Diagnostic> diagnostics) const;
};

} // namespace claw::workspace
