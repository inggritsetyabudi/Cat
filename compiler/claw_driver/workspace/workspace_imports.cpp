#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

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

    // Tutor text for an import item that is not in the module's
    // shared surface. "Does not share" alone conflates four
    // different mistakes, each with a different fix: the item is
    // declared but private, it is a `static` (never shareable),
    // the module only imports it itself (importing does not
    // re-share), the spelling differs only by case, or no such
    // item exists at all. Name which one happened; suggesting
    // `share` for a nonexistent item sends the user nowhere.
    auto missingItemMessage = [&](size_t moduleIndex,
                                  const std::string& moduleLabel,
                                  const std::string& itemName) {
        const std::string prefix = "Module '" + moduleLabel +
            "' does not share item '" + itemName + "'. Hint: ";
        const auto& target = project.units[moduleIndex];
        auto sameIgnoringCase = [](const std::string& a, const std::string& b) {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(a[i])) !=
                    std::tolower(static_cast<unsigned char>(b[i]))) {
                    return false;
                }
            }
            return true;
        };
        std::string caseMatch;
        if (target.ast) {
            for (const auto& decl : target.ast->declarations) {
                std::string declName;
                std::string shareExample;
                bool isStatic = false;
                if (const auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
                    declName = fn->name;
                    shareExample = "`share fn " + declName + "(...)`";
                } else if (const auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
                    declName = shape->name;
                    shareExample = "`share shape " + declName + " { ... }`";
                } else if (const auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
                    declName = choice->name;
                    shareExample = "`share choice " + declName + " { ... }`";
                } else if (const auto* contract = dynamic_cast<const ContractDecl*>(decl.get())) {
                    declName = contract->name;
                    shareExample = "`share contract " + declName + " { ... }`";
                } else if (const auto* stat = dynamic_cast<const StaticDecl*>(decl.get())) {
                    declName = stat->name;
                    isStatic = true;
                } else if (const auto* impl = dynamic_cast<const ImplementsDecl*>(decl.get())) {
                    // A method is not an importable item: it exports
                    // with its shape, so point at the shape import.
                    for (const auto& method : impl->methods) {
                        if (method->name == itemName) {
                            return prefix + "'" + itemName +
                                "' is a method of '" + impl->typeName +
                                "', not an importable item. Hint: import "
                                "the shape by name, for example `import " +
                                moduleLabel + ".{ " + impl->typeName +
                                " }`, then call `" + impl->typeName + "." +
                                itemName + "(...)` or `value." + itemName +
                                "(...)`.";
                        }
                    }
                    continue;
                } else {
                    continue;
                }
                if (const auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
                    for (const auto& variant : choice->variants) {
                        if (variant.tag == itemName) {
                            return prefix + "'" + itemName +
                                "' is a case of choice '" + choice->name +
                                "', not an importable item. Hint: import "
                                "the choice by name, for example `import " +
                                moduleLabel + ".{ " + choice->name +
                                " }`; its cases are then written by their "
                                "bare name where the expected type is known.";
                        }
                    }
                }
                if (declName == itemName) {
                    if (isStatic) {
                        return prefix + "a `static` cannot be shared or "
                            "imported; '" + itemName + "' stays private to '" +
                            moduleLabel + "'. Expose it through a shared "
                            "function there, for example `share fn get_" +
                            itemName + "() ...`, and import that instead.";
                    }
                    return prefix + "'" + itemName + "' is declared in '" +
                        moduleLabel + "' without `share`, so it stays "
                        "private to that module. Add `share` to its "
                        "declaration there, for example " + shareExample +
                        ", or use a shared item from that module instead.";
                }
                if (caseMatch.empty() && sameIgnoringCase(declName, itemName)) {
                    caseMatch = declName;
                }
            }
        }
        for (const auto& binding : target.importedBindings) {
            if (binding.name == itemName) {
                return prefix + "'" + moduleLabel + "' only imports '" +
                    itemName + "' itself; importing does not re-share an "
                    "item. Import '" + itemName + "' directly from the "
                    "module that defines and shares it.";
            }
            if (caseMatch.empty() && sameIgnoringCase(binding.name, itemName)) {
                caseMatch = binding.name;
            }
        }
        if (!caseMatch.empty()) {
            return prefix + "names are case-sensitive; did you mean '" +
                caseMatch + "'? Types start with an uppercase letter and "
                "functions with a lowercase letter, for example `import " +
                moduleLabel + ".{ " + caseMatch + " }`.";
        }
        return prefix + "'" + moduleLabel + "' declares no item named '" +
            itemName + "'. Check the spelling and case (types start with "
            "an uppercase letter, functions with a lowercase letter), or "
            "import it from the module that defines it.";
    };

    auto moduleFileHint = [](const std::vector<std::string>& segments) {
        std::string path;
        for (const auto& segment : segments) {
            if (!path.empty()) {
                path += "/";
            }
            path += segment;
        }
        return " Hint: no module file matches that path; check the "
               "spelling and case (module segments are lowercase), or "
               "create the file `" + path + ".cat` under the workspace root.";
    };

    auto joinSegments = [](const std::vector<std::string>& segments) {
        std::string label;
        for (const auto& segment : segments) {
            if (!label.empty()) {
                label += ".";
            }
            label += segment;
        }
        return label;
    };

    for (const auto& imp : imports) {
        if (imp.isSuper) {
            for (const auto& item : imp.items) {
                const size_t moduleIndex = loadUnitRecursive(resolveSiblingModule(importerPath, item.name, imp.span));
                auto binding = makeModuleBinding(item.name, moduleIndex);
                binding.name = importedItemName(item);
                binding.span = imp.span;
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
                    "Module name segment '" + segment + "' must start with a lowercase letter. Hint: module segments name files and are lowercase, for example `import src.math.{ add }`; a capitalized name is a type and is imported as an item, for example `import src.point.{ Point }`.",
                    imp.span);
            }
        }
        if (refersToWorkspaceEntryModule(baseSegments)) {
            throwDiagnostic(
                importerPath,
                "module",
                "Workspace entry 'main.cat' cannot be imported or used as a module. Hint: move the shared item into another module file, mark it `share` there, and import it from that module.",
                imp.span);
        }
        if (directItems.empty()) {
            const auto resolved = tryResolveModuleFile(baseSegments);
            if (resolved.has_value()) {
                const size_t moduleIndex = loadUnitRecursive(resolved.value());
                const std::string bindingName = imp.alias.empty() ? baseSegments.back() : imp.alias;
                auto binding = makeModuleBinding(bindingName, moduleIndex);
                binding.span = imp.span;
                bindings.push_back(std::move(binding));
                continue;
            }
            if (isExternalRoot(baseSegments)) {
                auto binding = makeExternalModuleBinding(baseSegments.front());
                if (!imp.alias.empty()) {
                    binding.name = imp.alias;
                }
                binding.span = imp.span;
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
                        binding.span = imp.span;
                        bindings.push_back(std::move(binding));
                        continue;
                    }
                    throwDiagnostic(importerPath, "module", missingItemMessage(parentIndex, joinSegments(parent), baseSegments.back()), imp.span);
                }
            }
            throwDiagnostic(importerPath, "module", "Unable to resolve imported module '" + imp.modulePath + "'." + moduleFileHint(baseSegments), imp.span);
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
                        missingItemMessage(baseIndex, joinSegments(baseSegments), item.name),
                        imp.span);
                }
                auto binding = it->second;
                binding.name = importedItemName(item);
                binding.span = imp.span;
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
                        "Module name '" + item.name + "' must start with a lowercase letter. Hint: this import group names submodule files, which are lowercase; a capitalized type is imported from its module file, for example `import src.point.{ Point }`.",
                        imp.span);
                }
                const auto childFile = normalizePath(namespaceDir.value() / (item.name + ".cat"));
                if (!std::filesystem::exists(childFile) || !std::filesystem::is_regular_file(childFile)) {
                    std::vector<std::string> childSegments = namespaceSegments;
                    childSegments.push_back(item.name);
                    throwDiagnostic(importerPath, "module", "Missing module file for '" + imp.modulePath + "." + item.name + "'." + moduleFileHint(childSegments), imp.span);
                }
                const size_t moduleIndex = loadUnitRecursive(childFile);
                auto binding = makeModuleBinding(item.name, moduleIndex);
                binding.name = importedItemName(item);
                binding.span = imp.span;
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
                binding.span = imp.span;
                bindings.push_back(std::move(binding));
            }
            continue;
        }

        throwDiagnostic(importerPath, "module", "Unable to resolve import group rooted at '" + imp.modulePath + "'." + moduleFileHint(baseSegments), imp.span);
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
                    (isType ? "an uppercase" : "a lowercase") +
                    " letter. Hint: an import alias keeps the case of "
                    "what it names — types are aliased with an uppercase "
                    "name, for example `import src.point.{ Point as "
                    "OtherPoint }`, and functions and modules with a "
                    "lowercase name, for example `import src.math as "
                    "left_math`.",
                binding.span);
        }
    }

    return bindings;
}

} // namespace claw::workspace
