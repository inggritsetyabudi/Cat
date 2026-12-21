#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <utility>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

size_t ProjectLoader::loadUnitRecursive(const std::filesystem::path& sourcePath) {
    const auto normalized = normalizePath(sourcePath);
    const std::string key = normalized.string();
    if (loadStack.find(key) != loadStack.end()) {
        throwDiagnostic(normalized, "module", "Cyclic module dependency detected.");
    }
    const auto existing = unitIndexByPath.find(key);
    if (existing != unitIndexByPath.end()) {
        return existing->second;
    }

    loadStack.insert(key);

    LoadedUnit unit;
    unit.path = normalized;
    unit.source = readFileText(normalized);
    unit.ast = parseSourceFile(normalized, unit.source);
    if (unit.ast && unit.ast->name.empty() && !project.structuredPackage) {
        unit.ast->name = normalized.stem().string();
    }
    validateModulePath(unit);

    project.units.push_back(std::move(unit));
    const size_t index = project.units.size() - 1;
    unitIndexByPath[key] = index;

    project.units[index].importedBindings = resolveImports(project.units[index]);

    loadStack.erase(key);
    return index;
}

std::filesystem::path ProjectLoader::resolveWorkspaceEntryPath(const std::filesystem::path& workspaceRoot) const {
    auto candidate = normalizePath(workspaceRoot / "main.cat");
    if (!std::filesystem::exists(candidate)) {
        const auto srcCandidate = normalizePath(workspaceRoot / "src" / "main.cat");
        if (std::filesystem::exists(srcCandidate)) candidate = srcCandidate;
    }
    if (!std::filesystem::exists(candidate) || !std::filesystem::is_regular_file(candidate)) {
        throwDiagnostic(
            workspaceRoot,
            "workspace",
            "Workspace must contain main.cat or src/main.cat as the entry source file. Hint: run `claw init` or add src/main.cat.");
    }
    return candidate;
}

LoadedProject ProjectLoader::load(const std::filesystem::path& inputPath) {
    project = LoadedProject{};
    project.target = defaultTargetSpec();
    unitIndexByPath.clear();
    exportCache.clear();
    loadStack.clear();

    project.inputPath = normalizePath(inputPath);

    auto loadWorkspaceConfigIfPresent = [&]() {
        if (project.configPath.has_value()) {
            project.config = loadProjectConfig(*project.configPath);
        } else {
            project.config.reset();
        }
    };

    if (std::filesystem::is_directory(project.inputPath)) {
        project.packageRoot = project.inputPath;
        project.configPath = detectWorkspaceConfig(project.packageRoot);
        project.structuredPackage = true;
        loadWorkspaceConfigIfPresent();
        project.entryIndex = loadUnitRecursive(resolveWorkspaceEntryPath(project.packageRoot));
        return std::move(project);
    }

    if (isSupportedConfigFile(project.inputPath)) {
        project.packageRoot = normalizePath(project.inputPath.parent_path());
        project.configPath = project.inputPath;
        project.structuredPackage = true;
        loadWorkspaceConfigIfPresent();
        project.entryIndex = loadUnitRecursive(resolveWorkspaceEntryPath(project.packageRoot));
        return std::move(project);
    }

    if (project.inputPath.filename() == "main.cat") {
        project.packageRoot = normalizePath(project.inputPath.parent_path());
        project.configPath = detectWorkspaceConfig(project.packageRoot);
        project.structuredPackage = true;
        loadWorkspaceConfigIfPresent();
        project.entryIndex = loadUnitRecursive(project.inputPath);
        return std::move(project);
    }

    if (const auto workspaceRoot = findWorkspaceRoot(project.inputPath.parent_path())) {
        project.packageRoot = *workspaceRoot;
        project.configPath = detectWorkspaceConfig(project.packageRoot);
        project.structuredPackage = true;
        loadWorkspaceConfigIfPresent();
        project.entryIndex = loadUnitRecursive(project.inputPath);
        return std::move(project);
    }

    project.packageRoot = normalizePath(project.inputPath.parent_path());
    project.entryIndex = loadUnitRecursive(project.inputPath);
    return std::move(project);
}

} // namespace claw::workspace
