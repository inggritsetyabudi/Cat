#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <utility>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

std::vector<ImportedBinding> ProjectLoader::resolveImports(const LoadedUnit& unit) {
    std::vector<ImportedBinding> bindings;
    const auto importerPath = unit.path;
    const size_t importerPackage = unit.packageIndex;
    const bool importerIsLibraryRoot = unit.isLibraryRoot;
    const std::string importerPackageName =
        importerPackage < project.packages.size()
            ? project.packages[importerPackage].name : std::string{};
    const auto imports = unit.ast ? unit.ast->imports : std::vector<ImportDecl>{};

    auto importedItemName = [](const ImportItem& item) {
        return item.alias.empty() ? item.name : item.alias;
    };

    // Attach the shape/choice declarations this
    // binding's types name transitively, so the
    // importer knows the fields of a maker-returned
    // shape it never imported by name. Identity-only
    // in the importer: the type stays unnameable
    // there, but a closure inside it is seen exactly
    // as when the type is imported by name.
    auto attachTransitiveTypes = [](
        ImportedBinding& binding,
        const std::unordered_map<std::string, ImportedBinding>&
            sharedItems) {
        std::vector<std::string> queue;
        std::unordered_set<std::string> seen;
        if (!binding.nominalIdentity.empty()) {
            seen.insert(binding.nominalIdentity);
        }
        const std::function<void(const ResolvedType&)> scanType =
            [&](const ResolvedType& type) {
                if (!type.nominalIdentity.empty() &&
                    seen.insert(type.nominalIdentity).second) {
                    queue.push_back(type.nominalIdentity);
                }
                for (const ResolvedType& param : type.params) {
                    scanType(param);
                }
            };
        const auto scanSignature =
            [&](const FunctionSignature& signature) {
                if (signature.receiverType.has_value()) {
                    scanType(*signature.receiverType);
                }
                for (const ResolvedType& param :
                     signature.paramTypes) {
                    scanType(param);
                }
                scanType(signature.returnType);
            };
        if (binding.functionSignature.has_value()) {
            scanSignature(*binding.functionSignature);
        }
        for (const auto& [name, signature] :
             binding.exportedMethods) {
            (void)name;
            scanSignature(signature);
        }
        if (binding.shapeInfo.has_value()) {
            for (const auto& [name, field] :
                 binding.shapeInfo->fields) {
                (void)name;
                scanType(field);
            }
        }
        if (binding.choiceInfo.has_value()) {
            for (const auto& [tag, variant] :
                 binding.choiceInfo->variants) {
                (void)tag;
                for (const ResolvedType& payload :
                     variant.payloadTypes) {
                    scanType(payload);
                }
            }
        }
        if (binding.contractInfo.has_value()) {
            for (const auto& [name, signature] :
                 binding.contractInfo->methods) {
                (void)name;
                scanSignature(signature);
            }
        }
        while (!queue.empty()) {
            const std::string identity = queue.back();
            queue.pop_back();
            for (const auto& [name, item] : sharedItems) {
                (void)name;
                if (item.nominalIdentity != identity) {
                    continue;
                }
                if (item.shapeInfo.has_value()) {
                    binding.transitiveShapes[identity] =
                        *item.shapeInfo;
                    for (const auto& [fieldName, field] :
                         item.shapeInfo->fields) {
                        (void)fieldName;
                        scanType(field);
                    }
                }
                if (item.choiceInfo.has_value()) {
                    binding.transitiveChoices[identity] =
                        *item.choiceInfo;
                    for (const auto& [tag, variant] :
                         item.choiceInfo->variants) {
                        (void)tag;
                        for (const ResolvedType& payload :
                             variant.payloadTypes) {
                            scanType(payload);
                        }
                    }
                }
                break;
            }
        }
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

    // The `sys` root carries no signatures yet: it is the one
    // opaque staged root. Declared dependencies are not opaque
    // (path and version dependencies load their real lib.cat
    // gate), and foreign signatures live in code, in
    // `foreign c { ... }` blocks (PRD section 22.6), never in
    // claw.toml.
    auto resolveDependencyFunctionBinding = [&](const std::string& dependencyRoot, const std::string& itemName) {
        (void)dependencyRoot;
        ImportedBinding binding;
        binding.name = itemName;
        binding.kind = SymbolKind::Function;
        return binding;
    };

    auto makeExternalModuleBinding = [&](const std::string& dependencyRoot) {
        ImportedBinding binding;
        binding.name = dependencyRoot;
        binding.kind = SymbolKind::Module;
        auto moduleInfo = std::make_shared<ModuleInfo>();
        moduleInfo->moduleName = dependencyRoot;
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
        std::vector<std::string> candidateNames;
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
                if (!declName.empty()) candidateNames.push_back(declName);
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
            candidateNames.push_back(binding.name);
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
        if (const std::string suggestion =
                closestNameSuggestion(candidateNames, itemName);
            !suggestion.empty()) {
            return prefix + "did you mean '" + suggestion + "'? '" +
                moduleLabel + "' declares no item named '" + itemName +
                "'; names are case-sensitive (types start with an "
                "uppercase letter, functions with a lowercase letter).";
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

    // The bundled stdlib is the official `std` package: an
    // external `std.*` import goes through its lib.cat gate
    // below, exactly like a dependency. Inside the stdlib
    // package itself, `std.*` (and a future `core.*`) is a
    // package-relative internal module path, like `src.api`
    // inside any library. `work.` names the workspace
    // explicitly, so it never reaches the stdlib.
    const bool importerIsStdlib = isStdlibPackage(importerPackage);
    auto resolveAnyModuleFile =
        [&](const std::vector<std::string>& segments, bool workPrefixed,
            std::string& nameOverride) -> std::optional<std::filesystem::path> {
        nameOverride.clear();
        if (!workPrefixed && isStdlibRoot(segments)) {
            if (!importerIsStdlib) {
                // External std/core never resolves to a file
                // directly: the gate branch (std) or the
                // staged-core diagnostic (core) handles it.
                return std::nullopt;
            }
            auto resolved = tryResolveModuleFile(segments);
            if (resolved.has_value()) {
                nameOverride = joinSegments(segments);
            }
            return resolved;
        }
        auto resolved = tryResolveModuleFile(segments);
        if (resolved.has_value() && importerPackage > 0) {
            // Internal module of a path dependency: identity
            // is package-prefixed so it cannot collide with a
            // same-spelled module in the consumer.
            nameOverride = importerPackageName + "." +
                           joinSegments(segments);
        }
        return resolved;
    };
    auto resolveAnyNamespaceDir =
        [&](const std::vector<std::string>& segments, bool workPrefixed)
        -> std::optional<std::filesystem::path> {
        if (!workPrefixed && isStdlibRoot(segments)) {
            if (!importerIsStdlib) {
                return std::nullopt;
            }
            return tryResolveNamespaceDir(segments);
        }
        return tryResolveNamespaceDir(segments);
    };
    auto stdlibMissingMessage =
        [&](const std::vector<std::string>& segments) {
        std::string searched;
        for (const auto& root : stdlibSearchRoots()) {
            if (!searched.empty()) {
                searched += ", ";
            }
            searched += "'" + root.string() + "'";
        }
        if (searched.empty()) {
            searched = "no stdlib location (set CLAW_STDLIB_DIR)";
        }
        return "Unable to resolve standard library module '" +
            joinSegments(segments) +
            "'. Hint: the stdlib package gate (stdlib/lib.cat) "
            "re-exports no such module (searched " +
            searched +
            "); check the spelling and case (module segments are "
            "lowercase), or import a module the stdlib ships, "
            "for example `import std.string.{ StringBuilder }`. "
            "A module file under stdlib/std/ that lib.cat does "
            "not re-export is internal to the stdlib package. "
            "A project folder named 'std/' does not shadow the "
            "bundled library.";
    };

    // Precise spans (integration batch 28): an import error points at
    // the path, the offending segment, or the item -- never at
    // the `import` keyword when the parser recorded better.
    auto pathSpanOf = [](const ImportDecl& imp) {
        return spanOr(imp.pathSpan, imp.span);
    };
    auto segmentSpanOf = [](const ImportDecl& imp, size_t segmentIndex) {
        if (!imp.pathSpan.isValid()) return imp.span;
        size_t offset = 0;
        for (size_t i = 0; i < segmentIndex; ++i) {
            const size_t dot = imp.modulePath.find('.', offset);
            if (dot == std::string::npos) return imp.pathSpan;
            offset = dot + 1;
        }
        const size_t dot = imp.modulePath.find('.', offset);
        const size_t length =
            (dot == std::string::npos ? imp.modulePath.size() : dot) -
            offset;
        return SourceSpan{imp.pathSpan.line,
                          imp.pathSpan.column + offset, length};
    };
    auto lastSegmentSpanOf = [&segmentSpanOf](const ImportDecl& imp) {
        size_t segments = 1;
        for (const char ch : imp.modulePath) {
            if (ch == '.') ++segments;
        }
        return segmentSpanOf(imp, segments - 1);
    };
    // `import src.maths` when `src/math.cat` exists is a typo:
    // name the module file one step away instead of only
    // suggesting creating the misspelled file.
    auto moduleSuggestionHint = [&](const std::vector<std::string>& segments) {
        std::string hint;
        if (segments.empty()) return hint;
        std::vector<std::string> parent(segments.begin(),
                                        segments.end() - 1);
        const auto parentDir = parent.empty()
            ? std::optional<std::filesystem::path>(project.packageRoot)
            : tryResolveNamespaceDir(parent);
        if (!parentDir.has_value()) return hint;
        std::vector<std::string> candidates;
        std::error_code ec;
        for (const auto& entry :
             std::filesystem::directory_iterator(parentDir.value(), ec)) {
            if (entry.is_regular_file(ec) &&
                entry.path().extension() == ".cat") {
                candidates.push_back(entry.path().stem().string());
            } else if (entry.is_directory(ec)) {
                const std::string dirName =
                    entry.path().filename().string();
                // Build output and hidden trees are not module
                // namespaces a typo could mean.
                if (dirName != "target" && dirName != "build" &&
                    (dirName.empty() || dirName.front() != '.')) {
                    candidates.push_back(dirName);
                }
            }
        }
        const std::string suggestion =
            closestNameSuggestion(candidates, segments.back());
        if (suggestion.empty()) return hint;
        std::vector<std::string> suggested = parent;
        suggested.push_back(suggestion);
        return " Hint: did you mean `import " + joinSegments(suggested) +
               "`? No module file matches '" + joinSegments(segments) +
               "'; check the spelling and case (module segments are "
               "lowercase), or create the file for the path you wrote "
               "under the workspace root.";
    };

    for (const auto& imp : imports) {
        // Without claw.toml only a single .cat file is loaded:
        // a local import is an added module file, and added
        // files need a project. Reject it here, before any
        // sibling file is resolved, with the init tutor --
        // whether or not the named module file exists. The
        // `std` package root resolves through the bundled
        // package gate, `core` is reserved with no shipped
        // modules, and `sys` keeps its opaque staged binding.
        // Units inside a package (the stdlib gate and its
        // modules) are exempt: their imports belong to that
        // package, not to the single file.
        if (!project.structuredPackage && importerPackage == 0) {
            const std::string rootSegment =
                splitModulePath(imp.modulePath).front();
            const bool externalRoot = !imp.isSuper &&
                (rootSegment == "core" || rootSegment == "std" ||
                 rootSegment == "sys");
            if (!externalRoot) {
                throwDiagnostic(
                    importerPath, "module",
                    "Single-file mode cannot import local module '" +
                        imp.modulePath +
                        "': without claw.toml only one .cat file is "
                        "loaded, and added module files need a "
                        "project. Hint: run `claw init '" +
                        project.packageRoot.string() +
                        "'` to create claw.toml (keep fn main in "
                        "root main.cat), then pass the project "
                        "folder; or remove the import and keep "
                        "everything in this one file.",
                    spanOr(imp.pathSpan, imp.span));
            }
        }
        if (imp.isSuper) {
            for (const auto& item : imp.items) {
                const auto sibling = resolveSiblingModule(importerPath, item.name, spanOr(item.span, imp.span));
                std::string siblingOverride;
                if (importerPackage > 0) {
                    const auto& pkgRoot =
                        project.packages[importerPackage].root;
                    auto relative = sibling.lexically_relative(pkgRoot);
                    relative.replace_extension();
                    // Inside the stdlib package the module
                    // identity is its package-relative path
                    // (`std.string`), not package-prefixed
                    // again (`std.std.string`).
                    siblingOverride =
                        importerIsStdlib ? std::string{}
                                         : importerPackageName;
                    for (const auto& part : relative) {
                        if (part.string() != ".") {
                            if (!siblingOverride.empty())
                                siblingOverride += ".";
                            siblingOverride += part.string();
                        }
                    }
                }
                const size_t moduleIndex = loadUnitRecursive(
                    sibling, siblingOverride, importerPackage);
                auto binding = makeModuleBinding(item.name, moduleIndex);
                binding.name = importedItemName(item);
                binding.span = item.alias.empty()
                    ? spanOr(item.span, imp.span)
                    : spanOr(item.aliasSpan, imp.span);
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
                throwDiagnostic(importerPath, "module", "Import 'work' alone names the workspace; add a module, e.g. `import work.math.{ add }`.", pathSpanOf(imp));
            }
        }
        // Direct item form: import work.module.Item (capital = shape/choice item)
        std::vector<ImportItem> directItems = imp.items;
        if (workPrefixed && directItems.empty() && baseSegments.size() >= 2 && hasUppercaseInitial(baseSegments.back())) {
            ImportItem item; item.name = baseSegments.back(); item.alias = imp.alias;
            directItems.push_back(item);
            baseSegments.pop_back();
        }
        for (size_t segmentIndex = 0; segmentIndex < baseSegments.size();
             ++segmentIndex) {
            const std::string& segment = baseSegments[segmentIndex];
            if (!hasLowercaseInitial(segment)) {
                throwDiagnostic(
                    importerPath,
                    "module",
                    "Module name segment '" + segment + "' must start with a lowercase letter. Hint: module segments name files and are lowercase, for example `import src.math.{ add }`; a capitalized name is a type and is imported as an item, for example `import src.point.{ Point }`.",
                    segmentSpanOf(imp, segmentIndex + (workPrefixed ? 1 : 0)));
            }
        }
        if (imp.isShared && !importerIsLibraryRoot) {
            throwDiagnostic(importerPath, "module",
                "`share import` re-exports an item and is only "
                "legal in a library package root lib.cat (the "
                "public API gate). Hint: move the re-export to "
                "lib.cat, or use a plain `import` here (importing "
                "does not re-share).", pathSpanOf(imp));
        }
        // One gate path for every library package, the
        // bundled `std` package included: import dep,
        // import dep.{...}, import dep.mod (re-exported
        // module only), direct item import dep.name. The
        // lib.cat gate decides what is visible; internal
        // submodules are not reachable.
        auto resolveGateImport = [&](
            const std::string& depName, size_t libIndex,
            const ExportSummary& summary, bool isStdlibGate) {
            auto gateHint = [&]() {
                return std::string(
                    " Hint: only share declarations and "
                    "`share import` re-exports in '") + depName +
                    "/lib.cat' are public; internal modules of '" +
                    depName + "' are not importable directly.";
            };
            if (baseSegments.size() == 1 && directItems.empty()) {
                auto binding = makeModuleBinding(
                    imp.alias.empty() ? depName : imp.alias,
                    libIndex);
                binding.span = imp.alias.empty()
                    ? pathSpanOf(imp)
                    : spanOr(imp.aliasSpan, imp.span);
                bindings.push_back(std::move(binding));
                return;
            }
            if (baseSegments.size() == 1) {
                for (const auto& item : directItems) {
                    const auto it =
                        summary.sharedItems.find(item.name);
                    if (it == summary.sharedItems.end()) {
                        throwDiagnostic(importerPath, "module",
                            missingItemMessage(libIndex, depName,
                                               item.name) +
                                gateHint(),
                            spanOr(item.span, lastSegmentSpanOf(imp)));
                    }
                    auto binding = it->second;
                    attachTransitiveTypes(binding,
                                          summary.sharedItems);
                    binding.name = importedItemName(item);
                    binding.span = item.alias.empty()
                        ? spanOr(item.span, lastSegmentSpanOf(imp))
                        : spanOr(item.aliasSpan, imp.span);
                    bindings.push_back(std::move(binding));
                }
                return;
            }
            // dep.mod[.item] / dep.mod.{items}: mod must be
            // a module re-exported by the gate.
            const auto modIt =
                summary.sharedItems.find(baseSegments[1]);
            if (modIt == summary.sharedItems.end() ||
                modIt->second.kind != SymbolKind::Module ||
                !modIt->second.moduleInfo) {
                // Direct item: import dep.name
                if (baseSegments.size() == 2 &&
                    directItems.empty() &&
                    modIt != summary.sharedItems.end()) {
                    auto binding = modIt->second;
                    attachTransitiveTypes(binding,
                                          summary.sharedItems);
                    binding.name = imp.alias.empty()
                        ? baseSegments[1] : imp.alias;
                    binding.span = imp.alias.empty()
                        ? lastSegmentSpanOf(imp)
                        : spanOr(imp.aliasSpan, imp.span);
                    bindings.push_back(std::move(binding));
                    return;
                }
                if (isStdlibGate &&
                    (!directItems.empty() ||
                     baseSegments.size() >= 3)) {
                    // std.<mod>.{...} / std.<mod>.<item>
                    // naming a module the gate does not
                    // re-export: the missing-stdlib-module
                    // diagnostic, naming the searched
                    // package locations.
                    throwDiagnostic(importerPath, "module",
                        stdlibMissingMessage(
                            {baseSegments[0], baseSegments[1]}),
                        segmentSpanOf(imp, 1));
                }
                throwDiagnostic(importerPath, "module",
                    "Module '" + depName + "' does not share '" +
                    baseSegments[1] + "'." + gateHint() +
                    " Add `share import ...` for it in lib.cat "
                    "if it should be public.",
                    segmentSpanOf(imp, 1));
            }
            const auto& exported =
                modIt->second.moduleInfo->exportedItems;
            if (baseSegments.size() == 2 && directItems.empty()) {
                auto binding = modIt->second;
                binding.name = imp.alias.empty()
                    ? baseSegments[1] : imp.alias;
                binding.span = imp.alias.empty()
                    ? lastSegmentSpanOf(imp)
                    : spanOr(imp.aliasSpan, imp.span);
                bindings.push_back(std::move(binding));
                return;
            }
            std::vector<ImportItem> items = directItems;
            if (items.empty() && baseSegments.size() == 3) {
                ImportItem item;
                item.name = baseSegments[2];
                item.alias = imp.alias;
                items.push_back(item);
            }
            if (items.empty() || baseSegments.size() > 3) {
                throwDiagnostic(importerPath, "module",
                    "Import path '" + imp.modulePath +
                    "' is too deep for a dependency module. "
                    "Hint: use `import " + depName + "." +
                    baseSegments[1] + ".{ item }`." + gateHint(),
                    pathSpanOf(imp));
            }
            for (const auto& item : items) {
                const auto it = exported.find(item.name);
                if (it == exported.end()) {
                    throwDiagnostic(importerPath, "module",
                        "Module '" + depName + "." +
                        baseSegments[1] + "' does not share item '" +
                        item.name + "'." + gateHint(),
                        spanOr(item.span, lastSegmentSpanOf(imp)));
                }
                auto binding = it->second;
                attachTransitiveTypes(binding, exported);
                binding.name = importedItemName(item);
                binding.span = item.alias.empty()
                    ? spanOr(item.span, lastSegmentSpanOf(imp))
                    : spanOr(item.aliasSpan, imp.span);
                bindings.push_back(std::move(binding));
            }
        };
        // The bundled stdlib package: external `std.*`
        // resolves through stdlib/lib.cat exactly like a
        // dependency gate. The name is reserved (no
        // dependency may be named `std`; config.cpp), so
        // this branch can never shadow a declared
        // dependency, and a local `std/` folder never
        // shadows the package. Inside the stdlib package
        // itself the same spelling is an internal module
        // path and falls through to file resolution below.
        if (!workPrefixed && !baseSegments.empty() &&
            baseSegments.front() == "std" && !importerIsStdlib) {
            const size_t stdPackage = ensureStdlibPackage(
                importerPath, pathSpanOf(imp),
                joinSegments(baseSegments));
            const auto stdRoot = project.packages[stdPackage].root;
            const size_t libIndex = loadUnitRecursive(
                normalizePath(stdRoot / "lib.cat"), "std",
                stdPackage, true);
            const auto summary =
                buildExportSummary(project.units[libIndex]);
            resolveGateImport("std", libIndex, summary, true);
            continue;
        }
        // `core` is a reserved root with no shipped modules
        // yet: external core.* is rejected by name instead
        // of resolving to a file behind the gate. When the
        // core layer lands it is re-exported through the
        // same lib.cat gate (a design decision then).
        if (!workPrefixed && !baseSegments.empty() &&
            baseSegments.front() == "core" && !importerIsStdlib) {
            throwDiagnostic(importerPath, "module",
                "Unable to resolve standard library module '" +
                joinSegments(baseSegments) +
                "'. Hint: the `core` layer ships no modules "
                "yet and the stdlib package gate "
                "(stdlib/lib.cat) re-exports none; import a "
                "shipped `std.*` module, for example "
                "`import std.string.{ StringBuilder }`. The "
                "`core` name stays reserved so nothing can "
                "shadow it.",
                pathSpanOf(imp));
        }
        // Dependency root: import dep.{...}, import dep,
        // import dep.mod (re-exported module only), direct
        // item import dep.name. The lib.cat gate decides what
        // is visible; internal submodules are not reachable.
        // A path dependency resolves to its folder; a locked
        // dependency (registry or git form) resolves through
        // paw.lock and the Paw cache, offline, or fails with the
        // `paw fetch` tutor -- never an opaque binding.
        if (!workPrefixed && !baseSegments.empty() &&
            project.config.has_value()) {
            const auto depIt =
                project.config->dependencies.find(baseSegments.front());
            if (depIt != project.config->dependencies.end()) {
                const std::string depName = baseSegments.front();
                // No silent shadowing either way.
                if (tryResolveModuleFile({depName}).has_value() ||
                    tryResolveNamespaceDir({depName}).has_value()) {
                    throwDiagnostic(importerPath, "module",
                        "'" + depName + "' is both a dependency "
                        "and a local module in this package; one name "
                        "must mean one thing. Hint: rename the local "
                        "module or the dependency.", pathSpanOf(imp));
                }
                const size_t depPackage =
                    depIt->second.path.empty()
                        ? ensureLockedDependency(
                              importerPackage, depName,
                              importerPath, pathSpanOf(imp))
                        : ensurePathDependency(
                              importerPackage, depName,
                              importerPath, pathSpanOf(imp));
                const auto depRoot =
                    project.packages[depPackage].root;
                const size_t libIndex = loadUnitRecursive(
                    normalizePath(depRoot / "lib.cat"), depName,
                    depPackage, true);
                const auto summary =
                    buildExportSummary(project.units[libIndex]);
                resolveGateImport(depName, libIndex, summary, false);
                continue;
            }
        }
        if (refersToWorkspaceEntryModule(baseSegments)) {
            throwDiagnostic(
                importerPath,
                "module",
                "Workspace entry 'main.cat' cannot be imported or used as a module. Hint: move the shared item into another module file, mark it `share` there, and import it from that module.",
                pathSpanOf(imp));
        }
        if (directItems.empty()) {
            std::string nameOverride;
            const auto resolved =
                resolveAnyModuleFile(baseSegments, workPrefixed, nameOverride);
            if (resolved.has_value()) {
                const size_t moduleIndex = loadUnitRecursive(
                    resolved.value(), nameOverride,
                    importerPackage);
                const std::string bindingName = imp.alias.empty() ? baseSegments.back() : imp.alias;
                auto binding = makeModuleBinding(bindingName, moduleIndex);
                binding.span = imp.alias.empty()
                    ? lastSegmentSpanOf(imp)
                    : spanOr(imp.aliasSpan, imp.span);
                bindings.push_back(std::move(binding));
                continue;
            }
            if (!workPrefixed && importerIsStdlib &&
                isStdlibRoot(baseSegments) &&
                baseSegments.size() < 2) {
                throwDiagnostic(importerPath, "module",
                    "Import '" + baseSegments.front() +
                    "' alone names this package's gate from "
                    "inside the stdlib package. Hint: import "
                    "the internal module directly, for example "
                    "`import std.fs.{ File }`.",
                    pathSpanOf(imp));
            }
            if (!workPrefixed && isExternalRoot(baseSegments)) {
                auto binding = makeExternalModuleBinding(baseSegments.front());
                if (!imp.alias.empty()) {
                    binding.name = imp.alias;
                }
                binding.span = imp.alias.empty()
                    ? segmentSpanOf(imp, workPrefixed ? 1 : 0)
                    : spanOr(imp.aliasSpan, imp.span);
                bindings.push_back(std::move(binding));
                continue;
            }
            // Direct item form: import work.module.name
            if (baseSegments.size() >= 2) {
                std::vector<std::string> parent(baseSegments.begin(), baseSegments.end() - 1);
                std::string parentOverride;
                if (const auto parentFile = resolveAnyModuleFile(
                        parent, workPrefixed, parentOverride)) {
                    const size_t parentIndex =
                        loadUnitRecursive(parentFile.value(), parentOverride, importerPackage);
                    const auto summary = buildExportSummary(project.units[parentIndex]);
                    const auto it = summary.sharedItems.find(baseSegments.back());
                    if (it != summary.sharedItems.end()) {
                        auto binding = it->second;
                        attachTransitiveTypes(binding,
                                              summary.sharedItems);
                        binding.name = imp.alias.empty() ? baseSegments.back() : imp.alias;
                        binding.span = imp.alias.empty()
                            ? lastSegmentSpanOf(imp)
                            : spanOr(imp.aliasSpan, imp.span);
                        bindings.push_back(std::move(binding));
                        continue;
                    }
                    throwDiagnostic(importerPath, "module", missingItemMessage(parentIndex, joinSegments(parent), baseSegments.back()), lastSegmentSpanOf(imp));
                }
            }
            if (!workPrefixed && isStdlibRoot(baseSegments)) {
                throwDiagnostic(importerPath, "module",
                                stdlibMissingMessage(baseSegments),
                                pathSpanOf(imp));
            }
            {
                const std::string suggestion =
                    moduleSuggestionHint(baseSegments);
                throwDiagnostic(importerPath, "module", "Unable to resolve imported module '" + imp.modulePath + "'." + (suggestion.empty() ? moduleFileHint(baseSegments) : suggestion), pathSpanOf(imp));
            }
        }

        std::string baseOverride;
        const auto baseModule =
            resolveAnyModuleFile(baseSegments, workPrefixed, baseOverride);
        if (baseModule.has_value()) {
            const size_t baseIndex =
                loadUnitRecursive(baseModule.value(), baseOverride, importerPackage);
            const auto summary = buildExportSummary(project.units[baseIndex]);
            for (const auto& item : directItems) {
                const auto it = summary.sharedItems.find(item.name);
                if (it == summary.sharedItems.end()) {
                    throwDiagnostic(
                        importerPath,
                        "module",
                        missingItemMessage(baseIndex, joinSegments(baseSegments), item.name),
                        spanOr(item.span, lastSegmentSpanOf(imp)));
                }
                auto binding = it->second;
                attachTransitiveTypes(binding, summary.sharedItems);
                binding.name = importedItemName(item);
                binding.span = item.alias.empty()
                    ? spanOr(item.span, lastSegmentSpanOf(imp))
                    : spanOr(item.aliasSpan, imp.span);
                bindings.push_back(std::move(binding));
            }
            continue;
        }

        std::vector<std::string> namespaceSegments = baseSegments;
        if (const auto namespaceDir =
                resolveAnyNamespaceDir(namespaceSegments, workPrefixed)) {
            for (const auto& item : directItems) {
                if (!hasLowercaseInitial(item.name)) {
                    throwDiagnostic(
                        importerPath,
                        "module",
                        "Module name '" + item.name + "' must start with a lowercase letter. Hint: this import group names submodule files, which are lowercase; a capitalized type is imported from its module file, for example `import src.point.{ Point }`.",
                        spanOr(item.span, imp.span));
                }
                const auto childFile = normalizePath(namespaceDir.value() / (item.name + ".cat"));
                std::vector<std::string> childSegments = namespaceSegments;
                childSegments.push_back(item.name);
                if (!std::filesystem::exists(childFile) || !std::filesystem::is_regular_file(childFile)) {
                    if (!workPrefixed && importerIsStdlib &&
                        isStdlibRoot(childSegments)) {
                        throwDiagnostic(importerPath, "module",
                                        stdlibMissingMessage(childSegments),
                                        spanOr(item.span, imp.span));
                    }
                    {
                        const std::string suggestion =
                            moduleSuggestionHint(childSegments);
                        throwDiagnostic(importerPath, "module", "Missing module file for '" + imp.modulePath + "." + item.name + "'." + (suggestion.empty() ? moduleFileHint(childSegments) : suggestion), spanOr(item.span, imp.span));
                    }
                }
                const std::string childOverride =
                    (!workPrefixed && importerIsStdlib &&
                     isStdlibRoot(childSegments))
                        ? joinSegments(childSegments)
                        : (importerPackage > 0
                               ? importerPackageName + "." +
                                     joinSegments(childSegments)
                               : std::string{});
                const size_t moduleIndex = loadUnitRecursive(
                    childFile, childOverride, importerPackage);
                auto binding = makeModuleBinding(item.name, moduleIndex);
                binding.name = importedItemName(item);
                binding.span = item.alias.empty()
                    ? spanOr(item.span, imp.span)
                    : spanOr(item.aliasSpan, imp.span);
                bindings.push_back(std::move(binding));
            }
            continue;
        }

        if (!workPrefixed && isStdlibRoot(baseSegments)) {
            throwDiagnostic(importerPath, "module",
                            stdlibMissingMessage(baseSegments),
                            pathSpanOf(imp));
        }
        if (!workPrefixed && isExternalRoot(baseSegments)) {
            for (const auto& item : directItems) {
                ImportedBinding binding;
                if (!item.name.empty() && std::isupper(static_cast<unsigned char>(item.name.front())) != 0) {
                    binding = ImportedBinding{item.name, SymbolKind::Shape};
                } else {
                    binding = resolveDependencyFunctionBinding(baseSegments.front(), item.name);
                }
                binding.name = importedItemName(item);
                binding.span = item.alias.empty()
                    ? spanOr(item.span, lastSegmentSpanOf(imp))
                    : spanOr(item.aliasSpan, imp.span);
                bindings.push_back(std::move(binding));
            }
            continue;
        }

        {
            const std::string suggestion = moduleSuggestionHint(baseSegments);
            throwDiagnostic(importerPath, "module", "Unable to resolve import group rooted at '" + imp.modulePath + "'." + (suggestion.empty() ? moduleFileHint(baseSegments) : suggestion), pathSpanOf(imp));
        }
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
