#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <array>
#include <system_error>
#include <utility>
#include <vector>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

size_t ProjectLoader::ensurePathDependency(
    size_t importerPackage, const std::string& name,
    const std::filesystem::path& importerPath, SourceSpan span) {
    const auto& importer = project.packages[importerPackage];
    const auto specIt = importer.config->dependencies.find(name);
    const DependencySpec spec = specIt->second;
    std::filesystem::path root = spec.path;
    if (root.is_relative()) root = importer.root / root;
    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(
        std::filesystem::absolute(root, ec), ec);
    root = normalizePath(canonical);
    const auto byName = packageIndexByName.find(name);
    if (byName != packageIndexByName.end()) {
        // The version assertion is validated on every call, not
        // only on first registration: in a diamond graph the
        // package may already be loaded through another importer
        // whose declaration carried no (or a matching) assertion,
        // and this importer's assertion must still hold. Load
        // order must never decide whether a wrong version passes.
        const auto& registered = project.packages[byName->second];
        if (!spec.version.empty() && registered.config.has_value() &&
            spec.version != registered.config->version) {
            throwDiagnostic(importerPath, "module",
                "Path dependency '" + name + "' declares version " +
                spec.version + " but the package at '" + root.string() +
                "' is version " + registered.config->version +
                ". Hint: update the version assertion in claw.toml, "
                "or point path at the matching package.",
                span);
        }
        if (registered.root != root) {
            throwDiagnostic(importerPath, "module",
                "Dependency '" + name + "' resolves to two different "
                "packages in one graph ('" +
                project.packages[byName->second].root.string() +
                "' and '" + root.string() +
                "'); one name has one version in a graph. Hint: "
                "align the path declarations, or rename one package.",
                span);
        }
        return byName->second;
    }
    const auto byRoot = packageIndexByRoot.find(root.string());
    if (byRoot != packageIndexByRoot.end()) {
        throwDiagnostic(importerPath, "module",
            "Package at '" + root.string() + "' is already in the "
            "graph as '" + project.packages[byRoot->second].name +
            "'; one package has one name in a graph (no rename yet). "
            "Hint: declare it under that name everywhere.", span);
    }
    if (!std::filesystem::is_directory(root, ec) ||
        !hasProjectManifest(root)) {
        throwDiagnostic(importerPath, "module",
            "Path dependency '" + name + "' at '" + root.string() +
            "' is not a package folder with claw.toml. Hint: point "
            "path at the library package root, or fix the relative "
            "path in claw.toml (it is relative to the manifest).",
            span);
    }
    ProjectConfig config = loadProjectConfig(root / "claw.toml");
    if (config.name != name) {
        throwDiagnostic(importerPath, "module",
            "Path dependency '" + name + "' points at package '" +
            config.name + "'; the dependency name must match "
            "project.name (rename is not supported yet). Hint: "
            "declare it as " + config.name + " = { path = \"...\" }.",
            span);
    }
    if (config.entry != "lib.cat") {
        throwDiagnostic(importerPath, "module",
            "Path dependency '" + name + "' is an application "
            "package; only a library package can be imported. "
            "Hint: in '" + root.string() + "/claw.toml' set "
            "entry = \"lib.cat\" and put the public API gate in "
            "root lib.cat.", span);
    }
    if (!spec.version.empty() && spec.version != config.version) {
        throwDiagnostic(importerPath, "module",
            "Path dependency '" + name + "' declares version " +
            spec.version + " but the package at '" + root.string() +
            "' is version " + config.version +
            ". Hint: update the version assertion in claw.toml, "
            "or point path at the matching package.", span);
    }
    if (!std::filesystem::is_regular_file(root / "lib.cat", ec)) {
        throwDiagnostic(importerPath, "module",
            "Library package '" + name + "' has no root lib.cat "
            "at '" + root.string() +
            "'. Hint: create lib.cat there; share declarations "
            "and share import re-exports in it are the public API.",
            span);
    }
    LoadedPackage package;
    package.name = name;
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
    packageIndexByName[name] = index;
    packageIndexByRoot[root.string()] = index;
    return index;
}

size_t ProjectLoader::loadUnitRecursive(
    const std::filesystem::path& sourcePath,
    const std::string& moduleNameOverride,
    size_t packageIndex, bool isLibraryRoot) {
    const auto normalized = normalizePath(sourcePath);
    const std::string key = normalized.string();
    if (loadStack.find(key) != loadStack.end()) {
        throwDiagnostic(normalized, "module", "Cyclic module dependency detected.");
    }
    // Import chains load recursively (each unit resolves its
    // imports before returning), so chain depth is compiler
    // stack depth. Bound it with a named diagnostic like the
    // parser nesting guard: a chain this deep is a layering
    // problem, not a program the compiler should segfault on
    // in a Debug build. The limit is on chain depth, not on
    // module count -- a wide project is unaffected.
    if (loadStack.size() >= 512) {
        throwDiagnostic(
            normalized, "module",
            "Module import chain is too deep (limit 512); the "
            "modules import each other in a chain longer than "
            "the compiler loads recursively. Hint: flatten the "
            "chain -- import shared items directly from the "
            "module that defines them instead of through a "
            "long sequence of forwarding modules.");
    }
    const auto existing = unitIndexByPath.find(key);
    if (existing != unitIndexByPath.end()) {
        return existing->second;
    }

    loadStack.insert(key);

    LoadedUnit unit;
    unit.path = normalized;
    unit.packageIndex = packageIndex;
    unit.isLibraryRoot = isLibraryRoot;
    unit.source = readFileText(normalized);
    unit.ast = parseSourceFile(normalized, unit.source);
    if (unit.ast && unit.ast->name.empty() && !project.structuredPackage) {
        unit.ast->name = normalized.stem().string();
    }
    // Logical (portable) path: dependency units are named by
    // package, stdlib units by import path, root units by
    // package-relative path.
    if (!moduleNameOverride.empty() &&
        (moduleNameOverride.rfind("std.", 0) == 0 ||
         moduleNameOverride.rfind("core.", 0) == 0)) {
        std::string logical = moduleNameOverride;
        for (auto& ch : logical) if (ch == '.') ch = '/';
        unit.logicalPath = logical + ".cat";
    } else if (packageIndex < project.packages.size() &&
               !project.packages[packageIndex].root.empty()) {
        const auto& package = project.packages[packageIndex];
        const auto relative =
            normalized.lexically_relative(package.root);
        unit.logicalPath = (packageIndex == 0
            ? relative
            : std::filesystem::path(package.name) / relative)
            .generic_string();
    }
    validateModulePath(unit, moduleNameOverride);

    project.units.push_back(std::move(unit));
    const size_t index = project.units.size() - 1;
    unitIndexByPath[key] = index;

    // Resolve this unit's imports in its own package context:
    // work./bare paths, dependencies and the entry guard all
    // belong to the importing package, not the root project.
    // Nested loads swap again and restore (stack discipline).
    const auto savedRoot = project.packageRoot;
    const auto savedConfig = project.config;
    if (packageIndex < project.packages.size() &&
        project.packages[packageIndex].config.has_value()) {
        project.packageRoot = project.packages[packageIndex].root;
        project.config = project.packages[packageIndex].config;
    }
    try {
        project.units[index].importedBindings =
            resolveImports(project.units[index]);
    } catch (...) {
        project.packageRoot = savedRoot;
        project.config = savedConfig;
        loadStack.erase(key);
        throw;
    }
    project.packageRoot = savedRoot;
    project.config = savedConfig;

    loadStack.erase(key);
    return index;
}

std::filesystem::path ProjectLoader::resolveWorkspaceEntryPath(const std::filesystem::path& workspaceRoot) const {
    // The one fn main of a project lives in root main.cat
    // (entry = "main.cat" in claw.toml); there is no src/main.cat
    // fallback layout.
    const auto candidate = normalizePath(workspaceRoot / "main.cat");
    if (!std::filesystem::exists(candidate) || !std::filesystem::is_regular_file(candidate)) {
        throwDiagnostic(
            workspaceRoot,
            "workspace",
            "Workspace must contain main.cat in the project root as the entry source file; fn main lives only in root main.cat. Hint: run `claw init` in an empty folder, or move src/main.cat to main.cat in the root and set entry = \"main.cat\" in claw.toml.");
    }
    return candidate;
}

namespace {

// Manifest spellings from the pre-claw.toml archive design.
// They are not a second manifest form: a folder holding one
// of these and no claw.toml is not a project, and the error
// names the file so the user converts it instead of guessing
// why the folder was refused.
constexpr std::array<const char*, 5> kLegacyManifestNames = {
    "claw.yaml", "claw.yml", "project.toml", "project.yaml", "project.yml",
};

bool lexists(const std::filesystem::path& path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    return !ec && std::filesystem::exists(status);
}

bool isLegacyManifestName(const std::filesystem::path& path) {
    for (const char* name : kLegacyManifestNames) {
        if (path.filename() == name) {
            return true;
        }
    }
    return false;
}

} // namespace

// One folder rule for every project verb (check, validate,
// build, run, llvm, hir, mir, lir, mir-check): a folder is a
// project exactly when it contains claw.toml, and then its
// entry is root main.cat. A folder without claw.toml is never
// silently promoted -- not by holding main.cat plus modules,
// not by holding exactly one .cat file, and not by sitting
// inside a project as a subfolder (which used to make
// src/ its own package root and write src/target/...). The
// rejection tutors the form that does work for the folder
// actually given. Without claw.toml the only input form is a
// single .cat file (see load()).
[[noreturn]] void ProjectLoader::throwFolderWithoutManifest(
    const std::filesystem::path& dir) const {
    const std::string shown = dir.string();
    if (const auto root = findProjectRoot(dir.parent_path())) {
        throwDiagnostic(
            dir, "workspace",
            "Folder '" + shown + "' is inside the project at '" +
                root->string() +
                "' but is not the project root, and a project is "
                "loaded from its root only. Hint: pass the project "
                "root '" +
                root->string() + "' or its root main.cat '" +
                (*root / "main.cat").string() +
                "' instead; a module file inside the project can "
                "still be checked on its own, and `claw init '" +
                shown +
                "'` would make this folder a separate nested "
                "project.");
    }
    for (const char* name : kLegacyManifestNames) {
        if (lexists(dir / name)) {
            throwDiagnostic(
                dir, "workspace",
                "Folder '" + shown + "' contains '" + name +
                    "' but no claw.toml: the project manifest is "
                    "claw.toml only, so this folder is not a "
                    "project yet. Hint: convert '" +
                    name +
                    "' to claw.toml ([project] name, version, "
                    "edition, entry = \"main.cat\", then "
                    "[dependencies]) beside root main.cat, or run "
                    "`claw init '" +
                    shown + "'` to create claw.toml.");
        }
    }
    // Name the single-file form when the folder holds exactly
    // one top-level .cat file; the scan is bounded and never
    // recurses (a folder tree is not searched for an entry).
    std::vector<std::filesystem::path> catFiles;
    bool hasRootMain = false;
    std::error_code ec;
    size_t scanned = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (++scanned > 2048 || catFiles.size() > 2) {
            break;
        }
        std::error_code entryEc;
        const auto status = entry.symlink_status(entryEc);
        if (entryEc || (!std::filesystem::is_regular_file(status) &&
                        !std::filesystem::is_symlink(status))) {
            continue;
        }
        if (entry.path().extension() != ".cat") {
            continue;
        }
        if (entry.path().filename() == "main.cat") {
            hasRootMain = true;
        }
        catFiles.push_back(entry.path());
    }
    if (hasRootMain && catFiles.size() > 1) {
        throwDiagnostic(
            dir, "workspace",
            "Folder '" + shown +
                "' has main.cat and other .cat files but no "
                "claw.toml, so it is not a project yet: without "
                "claw.toml only a single .cat file is loaded, and "
                "added module files need a project. Hint: run "
                "`claw init '" +
                shown +
                "'` to create claw.toml (the existing main.cat "
                "is kept), then pass the folder itself.");
    }
    if (catFiles.size() == 1) {
        throwDiagnostic(
            dir, "workspace",
            "Folder '" + shown +
                "' has no claw.toml, so it is not a project: "
                "without claw.toml only a single .cat file is "
                "loaded, never a folder. Hint: pass the file "
                "itself, '" +
                catFiles.front().string() +
                "', as the input, or run `claw init '" + shown +
                "'` to make the folder a project (claw.toml + "
                "root main.cat).");
    }
    throwDiagnostic(
        dir, "workspace",
        "Folder '" + shown +
            "' has no claw.toml, so it is not a project: without "
            "claw.toml only a single .cat file is loaded, never a "
            "folder. Hint: run `claw init '" +
            shown +
            "'` to create a project there (claw.toml + root "
            "main.cat), or pass a single .cat file directly.");
}

LoadedProject ProjectLoader::load(const std::filesystem::path& inputPath) {
    project = LoadedProject{};
    project.target = defaultTargetSpec();
    unitIndexByPath.clear();
    exportCache.clear();
    loadStack.clear();

    packageIndexByName.clear();
    packageIndexByRoot.clear();
    pawLockEntries.reset();
    project.inputPath = normalizePath(inputPath);
    const std::filesystem::path& input = project.inputPath;

    // Load one claw.toml project: manifest first (an invalid
    // claw.toml is CAT0005 even when root main.cat is also
    // missing), then the entry unit. `entryFile` is the root
    // main.cat for a folder/claw.toml/root-main input, or the
    // named module file for a module-inside-project input
    // (check/inspection of that module in project context;
    // build/run/validate reject a non-entry module in the
    // driver, where the verb is known).
    auto loadProject = [&](const std::filesystem::path& root,
                           const std::filesystem::path* entryFile) {
        project.packageRoot = root;
        project.configPath = root / "claw.toml";
        project.structuredPackage = true;
        project.config = loadProjectConfig(*project.configPath);
        project.isLibrary = project.config->entry == "lib.cat";
        LoadedPackage rootPackage;
        rootPackage.name = project.config->name;
        rootPackage.root = root;
        rootPackage.config = project.config;
        rootPackage.isLibrary = project.isLibrary;
        project.packages.push_back(std::move(rootPackage));
        packageIndexByName[project.config->name] = 0;
        packageIndexByRoot[root.string()] = 0;
        project.linkLibraries = project.config->linkLibraries;
        // Version dependencies are validated against paw.lock
        // and the Paw cache before any source loads: claw is
        // offline, so a missing lock/cache is the `paw fetch`
        // tutor here, not an opaque binding later.
        validateRootVersionDependencies(root);
        std::filesystem::path entry;
        bool entryIsLibraryRoot = false;
        if (entryFile != nullptr) {
            entry = *entryFile;
            entryIsLibraryRoot = project.isLibrary &&
                normalizePath(entry) == normalizePath(root / "lib.cat");
        } else if (project.isLibrary) {
            entry = normalizePath(root / "lib.cat");
            if (!std::filesystem::is_regular_file(entry)) {
                throwDiagnostic(root, "workspace",
                    "Library package must contain lib.cat in the "
                    "project root as its public API gate (entry = "
                    "\"lib.cat\" in claw.toml). Hint: create lib.cat "
                    "with share declarations / share import "
                    "re-exports, or set entry = \"main.cat\" for an "
                    "application.");
            }
            entryIsLibraryRoot = true;
        } else {
            entry = resolveWorkspaceEntryPath(root);
        }
        project.entryIndex = loadUnitRecursive(
            entry, project.isLibrary && entryIsLibraryRoot
                       ? project.config->name : std::string{},
            0, entryIsLibraryRoot);
        return std::move(project);
    };

    std::error_code ec;
    if (std::filesystem::is_directory(input, ec)) {
        if (hasProjectManifest(input)) {
            return loadProject(input, nullptr);
        }
        throwFolderWithoutManifest(input);
    }

    if (!std::filesystem::is_regular_file(input, ec)) {
        throwDiagnostic(
            input, "module",
            "Input '" + input.string() +
                "' is not a regular file or folder. Hint: pass a "
                ".cat source file, a project folder containing "
                "claw.toml, or the claw.toml file itself.");
    }

    if (input.filename() == "claw.toml") {
        return loadProject(normalizePath(input.parent_path()), nullptr);
    }

    // An explicitly named regular file is loaded as Cat
    // source as given, whatever its extension: integration batch 28
    // ratified `claw build collide/foo.ll collide/foo`
    // succeeding with the source byte-identical (no sibling
    // .ll is ever written), so tightening this to .cat-only
    // would be a new surface decision, not a folder-rule
    // alignment. The one exception is a legacy manifest
    // spelling, which is rejected by name below because the
    // manifest is claw.toml only. (doc stays .cat-only, as
    // documented; see the report's extension-policy option.)
    if (isLegacyManifestName(input)) {
        throwDiagnostic(
            input, "module",
            "Input '" + input.string() +
                "' is not a project manifest: the manifest is "
                "claw.toml only. Hint: convert it to claw.toml "
                "in the same folder ([project] name, version, "
                "edition, entry = \"main.cat\", then "
                "[dependencies]), or pass the project folder "
                "once claw.toml exists.");
    }

    // A .cat file inside a project (nearest claw.toml ancestor
    // wins, so a nested project is its own root) loads in
    // project context rooted at that project -- never at the
    // file's subfolder, so output can never land in
    // src/target/... and imports resolve from the root.
    if (const auto root = findProjectRoot(input.parent_path())) {
        return loadProject(*root, &input);
    }

    // Standalone single file: no claw.toml ancestor. This is
    // the only no-manifest form; local imports are rejected in
    // resolveImports with an init tutor, and the default
    // output is build/<stem> beside the file (see
    // defaultNativeOutputPath), main.cat included.
    project.packageRoot = normalizePath(input.parent_path());
    LoadedPackage standalone;
    standalone.root = project.packageRoot;
    project.packages.push_back(std::move(standalone));
    project.entryIndex = loadUnitRecursive(input);
    return std::move(project);
}

} // namespace claw::workspace
