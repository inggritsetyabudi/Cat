#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
#include <limits.h>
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

    const std::string& root = segments.front();
    if (root == "core" || root == "std" || root == "sys") {
        return true;
    }

    if (!project.config.has_value()) return false;
    const auto it = project.config->dependencies.find(root);
    // A path dependency resolves to real source (its lib.cat
    // gate); only a version-only dependency stays opaque
    // until Paw/registry exists.
    return it != project.config->dependencies.end() &&
           it->second.path.empty();
}

bool ProjectLoader::isStdlibRoot(const std::vector<std::string>& segments) const {
    if (segments.empty()) {
        return false;
    }
    const std::string& root = segments.front();
    return root == "std" || root == "core";
}

// Where the bundled stdlib tree lives, most specific first:
// an explicit CLAW_STDLIB_DIR (packaging and tests), then
// beside the compiler executable (the release tarball and a
// `bin/` install keep `stdlib/` next to or one level above
// `claw`), which also covers a dev build directory inside
// the repo (`build-*/claw` -> `../stdlib`). The working
// directory and the project tree are deliberately not
// searched: a project folder named `stdlib/` or `std/` must
// not shadow the library the compiler ships.
std::vector<std::filesystem::path> ProjectLoader::stdlibSearchRoots() const {
    std::vector<std::filesystem::path> roots;
    if (const char* env = std::getenv("CLAW_STDLIB_DIR");
        env != nullptr && *env != '\0') {
        roots.push_back(normalizePath(std::filesystem::path(env)));
        return roots;
    }
#if defined(__unix__) || defined(__APPLE__)
    char exeBuffer[PATH_MAX];
    const ssize_t exeLength =
        ::readlink("/proc/self/exe", exeBuffer, sizeof(exeBuffer) - 1);
    if (exeLength > 0) {
        exeBuffer[exeLength] = '\0';
        const auto exeDir =
            std::filesystem::path(exeBuffer).parent_path();
        roots.push_back(normalizePath(exeDir / "stdlib"));
        roots.push_back(normalizePath(exeDir / ".." / "stdlib"));
    }
#endif
    return roots;
}

std::optional<std::filesystem::path> ProjectLoader::tryResolveStdlibModuleFile(
    const std::vector<std::string>& segments) {
    if (!isStdlibRoot(segments) || segments.size() < 2) {
        return std::nullopt;
    }
    for (const auto& root : stdlibSearchRoots()) {
        auto candidate = root;
        for (const auto& segment : segments) {
            candidate /= segment;
        }
        candidate += ".cat";
        candidate = normalizePath(candidate);
        if (std::filesystem::exists(candidate) &&
            std::filesystem::is_regular_file(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> ProjectLoader::tryResolveStdlibNamespaceDir(
    const std::vector<std::string>& segments) {
    if (!isStdlibRoot(segments)) {
        return std::nullopt;
    }
    for (const auto& root : stdlibSearchRoots()) {
        auto candidate = root;
        for (const auto& segment : segments) {
            candidate /= segment;
        }
        candidate = normalizePath(candidate);
        if (std::filesystem::exists(candidate) &&
            std::filesystem::is_directory(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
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
                "Module name segment '" + segment + "' must start with a lowercase letter.");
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

} // namespace claw::workspace
