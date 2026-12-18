#include "driver/workspace/workspace_internal.h"

#include "frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

std::vector<ImportedBinding> ProjectLoader::resolveImports(const LoadedUnit& unit) {
    std::vector<ImportedBinding> bindings;
    const auto importerPath = unit.path;
    const auto imports = unit.ast ? unit.ast->imports : std::vector<ImportDecl>{};

    auto importedItemName = [](const ImportItem& item) {
        return item.alias.empty() ? item.name : item.alias;
    };

    auto makeModuleBinding = [&](const std::string& name, size_t unitIndex) {
        ImportedBinding binding;
        binding.name = name;
        binding.kind = SymbolKind::Module;

        auto moduleInfo = std::make_shared<ModuleInfo>();
        moduleInfo->moduleName = project.units[unitIndex].ast ? project.units[unitIndex].ast->name : std::string{};
        moduleInfo->exportedItems = buildExportSummary(project.units[unitIndex]).sharedItems;
        binding.moduleInfo = std::move(moduleInfo);
        return binding;
    };

    auto resolveDependencyFunctionBinding = [&](const std::string& dependencyRoot, const std::string& itemName) {
        ImportedBinding binding;
        binding.name = itemName;
        binding.kind = SymbolKind::Function;

        if (!project.config.has_value()) {
            return binding;
        }

        const auto specIt = project.config->dependencySpecs.find(dependencyRoot);
        if (specIt == project.config->dependencySpecs.end()) {
            return binding;
        }

        const auto contractIt = specIt->second.functions.find(itemName);
        if (contractIt == specIt->second.functions.end()) {
            return binding;
        }

        std::vector<Diagnostic> diagnostics;
        const auto signature = parseDependencyFunctionSignature(
            project.config->path,
            dependencyRoot,
            itemName,
            specIt->second,
            contractIt->second,
            &diagnostics);
        if (!diagnostics.empty()) {
            throwDiagnostics(std::move(diagnostics));
        }
        if (signature.has_value()) {
            binding.functionSignature = *signature;
        }
        return binding;
    };

    auto makeExternalModuleBinding = [&](const std::string& dependencyRoot) {
        ImportedBinding binding;
        binding.name = dependencyRoot;
        binding.kind = SymbolKind::Module;

        if (!project.config.has_value()) {
            return binding;
        }

        const auto specIt = project.config->dependencySpecs.find(dependencyRoot);
        if (specIt == project.config->dependencySpecs.end() || specIt->second.functions.empty()) {
            return binding;
        }

        auto moduleInfo = std::make_shared<ModuleInfo>();
        moduleInfo->moduleName = dependencyRoot;
        std::vector<Diagnostic> diagnostics;
        for (const auto& [functionName, contract] : specIt->second.functions) {
            ImportedBinding exported;
            exported.name = functionName;
            exported.kind = SymbolKind::Function;
            const auto signature = parseDependencyFunctionSignature(
                project.config->path,
                dependencyRoot,
                functionName,
                specIt->second,
                contract,
                &diagnostics);
            if (signature.has_value()) {
                exported.functionSignature = *signature;
            }
            moduleInfo->exportedItems[functionName] = std::move(exported);
        }
        if (!diagnostics.empty()) {
            throwDiagnostics(std::move(diagnostics));
        }

        binding.moduleInfo = std::move(moduleInfo);
        return binding;
    };

    for (const auto& imp : imports) {
        if (imp.isSuper) {
            for (const auto& item : imp.items) {
                const size_t moduleIndex = loadUnitRecursive(resolveSiblingModule(importerPath, item.name, imp.span));
                auto binding = makeModuleBinding(item.name, moduleIndex);
                binding.name = importedItemName(item);
                bindings.push_back(std::move(binding));
            }
            continue;
        }

        auto baseSegments = splitModulePath(imp.modulePath);
        // `work` names the workspace root: import work.module.item
        const bool workPrefixed = !baseSegments.empty() && baseSegments.front() == "work";
        if (workPrefixed) {
            baseSegments.erase(baseSegments.begin());
            if (baseSegments.empty()) {
                throwDiagnostic(importerPath, "module", "Import 'work' alone names the workspace; add a module, e.g. `import work.math.{ add }`.", imp.span);
            }
        }
        // Direct item form: import work.module.Item (capital = shape/choice item)
        std::vector<ImportItem> directItems = imp.items;
        if (workPrefixed && directItems.empty() && baseSegments.size() >= 2 && hasUppercaseInitial(baseSegments.back())) {
            ImportItem item; item.name = baseSegments.back(); item.alias = imp.alias;
            directItems.push_back(item);
            baseSegments.pop_back();
        }
        for (const auto& segment : baseSegments) {
            if (!hasLowercaseInitial(segment)) {
                throwDiagnostic(
                    importerPath,
                    "module",
                    "Module name segment '" + segment + "' must start with a lowercase letter.",
                    imp.span);
            }
        }
        if (refersToWorkspaceEntryModule(baseSegments)) {
            throwDiagnostic(
                importerPath,
                "module",
                "Workspace entry 'main.cat' cannot be imported or treated as a module surface.",
                imp.span);
        }
        if (directItems.empty()) {
            const auto resolved = tryResolveModuleFile(baseSegments);
            if (resolved.has_value()) {
                const size_t moduleIndex = loadUnitRecursive(resolved.value());
                const std::string bindingName = imp.alias.empty() ? baseSegments.back() : imp.alias;
                bindings.push_back(makeModuleBinding(bindingName, moduleIndex));
                continue;
            }
            if (isExternalRoot(baseSegments)) {
                auto binding = makeExternalModuleBinding(baseSegments.front());
                if (!imp.alias.empty()) {
                    binding.name = imp.alias;
                }
                bindings.push_back(std::move(binding));
                continue;
            }
            // Direct item form: import work.module.name
            if (baseSegments.size() >= 2) {
                std::vector<std::string> parent(baseSegments.begin(), baseSegments.end() - 1);
                if (const auto parentFile = tryResolveModuleFile(parent)) {
                    const size_t parentIndex = loadUnitRecursive(parentFile.value());
                    const auto summary = buildExportSummary(project.units[parentIndex]);
                    const auto it = summary.sharedItems.find(baseSegments.back());
                    if (it != summary.sharedItems.end()) {
                        auto binding = it->second;
                        binding.name = imp.alias.empty() ? baseSegments.back() : imp.alias;
                        bindings.push_back(std::move(binding));
                        continue;
                    }
                    throwDiagnostic(importerPath, "module", "Module does not share item '" + baseSegments.back() + "'. Hint: mark it `share` in its file to import it.", imp.span);
                }
            }
            throwDiagnostic(importerPath, "module", "Unable to resolve imported module '" + imp.modulePath + "'.", imp.span);
        }

        const auto baseModule = tryResolveModuleFile(baseSegments);
        if (baseModule.has_value()) {
            const size_t baseIndex = loadUnitRecursive(baseModule.value());
            const auto summary = buildExportSummary(project.units[baseIndex]);
            for (const auto& item : directItems) {
                const auto it = summary.sharedItems.find(item.name);
                if (it == summary.sharedItems.end()) {
                    throwDiagnostic(
                        importerPath,
                        "module",
                        "Module '" + imp.modulePath + "' does not share item '" + item.name + "'.",
                        imp.span);
                }
                auto binding = it->second;
                binding.name = importedItemName(item);
                bindings.push_back(std::move(binding));
            }
            continue;
        }

        std::vector<std::string> namespaceSegments = baseSegments;
        if (const auto namespaceDir = tryResolveNamespaceDir(namespaceSegments)) {
            for (const auto& item : directItems) {
                if (!hasLowercaseInitial(item.name)) {
                    throwDiagnostic(
                        importerPath,
                        "module",
                        "Module name '" + item.name + "' must start with a lowercase letter.",
                        imp.span);
                }
                const auto childFile = normalizePath(namespaceDir.value() / (item.name + ".cat"));
                if (!std::filesystem::exists(childFile) || !std::filesystem::is_regular_file(childFile)) {
                    throwDiagnostic(importerPath, "module", "Missing module file for '" + imp.modulePath + "." + item.name + "'.", imp.span);
                }
                const size_t moduleIndex = loadUnitRecursive(childFile);
                auto binding = makeModuleBinding(item.name, moduleIndex);
                binding.name = importedItemName(item);
                bindings.push_back(std::move(binding));
            }
            continue;
        }

        if (isExternalRoot(baseSegments)) {
            for (const auto& item : directItems) {
                ImportedBinding binding;
                if (!item.name.empty() && std::isupper(static_cast<unsigned char>(item.name.front())) != 0) {
                    binding = ImportedBinding{item.name, SymbolKind::Shape};
                } else {
                    binding = resolveDependencyFunctionBinding(baseSegments.front(), item.name);
                }
                binding.name = importedItemName(item);
                bindings.push_back(std::move(binding));
            }
            continue;
        }

        throwDiagnostic(importerPath, "module", "Unable to resolve import group rooted at '" + imp.modulePath + "'.", imp.span);
    }

    for (const auto& binding : bindings) {
        const bool isType = binding.kind == SymbolKind::Shape ||
                            binding.kind == SymbolKind::Choice ||
                            binding.kind == SymbolKind::Contract;
        const bool validInitial = isType ? hasUppercaseInitial(binding.name) : hasLowercaseInitial(binding.name);
        if (!validInitial) {
            const std::string label = binding.kind == SymbolKind::Module
                ? "Module name"
                : (isType ? "Type name" : "Imported name");
            throwDiagnostic(
                importerPath,
                "module",
                label + " '" + binding.name + "' must start with " +
                    (isType ? "an uppercase" : "a lowercase") + " letter.");
        }
    }

    return bindings;
}

} // namespace claw::workspace
