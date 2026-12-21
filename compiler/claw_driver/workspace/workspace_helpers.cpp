#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_frontend/lexer/lexer.h"
#include "claw_frontend/parser/parser.h"

#include <cctype>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

namespace workspace_detail {

ResolvedType makePlainResolvedType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Plain;
    return type;
}

bool hasLowercaseInitial(const std::string& name) {
    return !name.empty() && std::islower(static_cast<unsigned char>(name.front())) != 0;
}

bool hasUppercaseInitial(const std::string& name) {
    return !name.empty() && std::isupper(static_cast<unsigned char>(name.front())) != 0;
}

TypeCatalog buildExportTypeCatalog(const LoadedUnit& unit) {
    TypeCatalog catalog;

    for (const auto& binding : unit.importedBindings) {
        if (binding.kind == SymbolKind::Shape) {
            if (binding.shapeInfo.has_value() && binding.shapeInfo->isViewShape) {
                catalog.registerViewShapeName(binding.name, binding.shapeInfo->scopeParamName);
            } else {
                catalog.registerShapeName(
                    binding.name,
                    binding.shapeInfo.has_value()
                        ? std::optional<size_t>(binding.shapeInfo->typeParams.size())
                        : std::nullopt);
            }
        } else if (binding.kind == SymbolKind::Choice) {
            catalog.registerChoiceName(
                binding.name,
                binding.choiceInfo.has_value()
                    ? std::optional<size_t>(binding.choiceInfo->typeParams.size())
                    : std::nullopt);
        }
        catalog.registerNominalIdentity(binding.name, binding.nominalIdentity);
    }

    if (!unit.ast) {
        return catalog;
    }

    for (const auto& decl : unit.ast->declarations) {
        if (auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
            if (!shape->isShared) {
                continue;
            }
            if (shape->isViewShape) {
                catalog.registerViewShapeName(shape->name, shape->scopeParamName);
            } else {
                catalog.registerShapeName(shape->name, shape->typeParams.size());
            }
            catalog.registerNominalIdentity(shape->name, nominalTypeIdentity(unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>"), shape->name));
        } else if (auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
            if (!choice->isShared) {
                continue;
            }
            catalog.registerChoiceName(choice->name, choice->typeParams.size());
            if (!isBuiltinChoiceTemplateDecl(*choice)) {
                catalog.registerNominalIdentity(choice->name, nominalTypeIdentity(unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>"), choice->name));
            }
        }
    }

    return catalog;
}

void attachDiagnosticPath(std::vector<Diagnostic>* diagnostics, const std::filesystem::path& path) {
    if (!diagnostics) {
        return;
    }

    for (auto& diagnostic : *diagnostics) {
        if (diagnostic.path.empty()) {
            diagnostic.path = path.string();
        }
    }
}

bool containsRawAddressType(const ResolvedType& type) {
    if (type.name == "Addr" || type.name == "RawPtr" || type.name == "RawMut") {
        return true;
    }
    for (const auto& param : type.params) {
        if (containsRawAddressType(param)) {
            return true;
        }
    }
    return false;
}

bool requiresFfiStableBoundary(const DependencySpec& dependency, const DependencyFunctionContract& contract) {
    return !contract.rawOnly && !dependency.abi.empty() && dependency.abi != "claw";
}

std::optional<TypeLayoutInfo> computeExternalBoundaryLayout(const ResolvedType& type) {
    static const AnalysisResult emptyAnalysis;
    static const TargetSpec target = defaultTargetSpec();
    return computeTypeLayout(type, emptyAnalysis, target);
}

bool isFfiStableBoundaryType(const ResolvedType& type) {
    const auto layout = computeExternalBoundaryLayout(type);
    return layout.has_value() && layout->ffiStable;
}

void pushContractDiagnostic(
    std::vector<Diagnostic>* diagnostics,
    const std::filesystem::path& path,
    const std::string& dependencyRoot,
    const std::string& itemName,
    const std::string& message) {
    diagnostics->push_back(Diagnostic{
        "config",
        "Dependency contract '" + dependencyRoot + "." + itemName + "': " + message,
        {},
        path.string()});
}

bool canSourceViewReturnFromParam(const ResolvedType& returnType, const ResolvedType& paramType) {
    if (!returnType.isView() || !paramType.isView()) {
        return false;
    }
    if (returnType.name != paramType.name || returnType.params.size() != paramType.params.size()) {
        return false;
    }
    for (size_t i = 0; i < returnType.params.size(); ++i) {
        if (!sameType(returnType.params[i], paramType.params[i])) {
            return false;
        }
    }
    if (returnType.viewKind == paramType.viewKind) {
        return true;
    }
    return returnType.viewKind == "ref" && paramType.viewKind == "ref mut";
}

std::optional<FunctionSignature> parseDependencyFunctionSignature(
    const std::filesystem::path& configPath,
    const std::string& dependencyRoot,
    const std::string& itemName,
    const DependencySpec& dependency,
    const DependencyFunctionContract& contract,
    std::vector<Diagnostic>* diagnostics) {
    try {
        Lexer lexer(contract.declaration);
        Parser parser(lexer.tokenize());
        auto module = parser.parseFile();
        if (!module || module->declarations.size() != 1) {
            pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, "must contain exactly one function declaration.");
            return std::nullopt;
        }

        auto* fn = dynamic_cast<FnDecl*>(module->declarations.front().get());
        if (!fn) {
            pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, "must declare a function.");
            return std::nullopt;
        }
        if (fn->name != itemName) {
            pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, "function name must match the imported item name.");
            return std::nullopt;
        }

        TypeCatalog catalog;
        std::vector<Diagnostic> typeDiagnostics;
        FunctionSignature signature;
        signature.isExternal = true;
        signature.externalInfo = ExternalCallableInfo{dependencyRoot, dependency.abi.empty() ? std::string("claw") : dependency.abi, fn->name, contract.rawOnly};

        for (const auto& param : fn->params) {
            signature.paramTypes.push_back(catalog.resolveType(param.type.get(), {}, &typeDiagnostics));
        }
        signature.returnType = fn->returnType
            ? catalog.resolveType(fn->returnType.get(), {}, &typeDiagnostics)
            : makePlainResolvedType("Unit");

        if (!contract.rawOnly) {
            for (const auto& paramType : signature.paramTypes) {
                if (containsRawAddressType(paramType)) {
                    pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, "safe contracts may not expose raw address types in parameters.");
                    return std::nullopt;
                }
            }
            if (containsRawAddressType(signature.returnType)) {
                pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, "safe contracts may not expose raw address types in returns.");
                return std::nullopt;
            }
            if (signature.returnType.viewKind == "ref mut") {
                pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, "safe contracts may not return ref mut views.");
                return std::nullopt;
            }
            if (requiresFfiStableBoundary(dependency, contract)) {
                for (const auto& paramType : signature.paramTypes) {
                    if (!isFfiStableBoundaryType(paramType)) {
                        pushContractDiagnostic(
                            diagnostics,
                            configPath,
                            dependencyRoot,
                            itemName,
                            "safe contracts with ABI '" + dependency.abi + "' require FFI-stable parameter types, got " +
                                paramType.describe() + ".");
                        return std::nullopt;
                    }
                }
                if (!isFfiStableBoundaryType(signature.returnType)) {
                    pushContractDiagnostic(
                        diagnostics,
                        configPath,
                        dependencyRoot,
                        itemName,
                        "safe contracts with ABI '" + dependency.abi + "' require an FFI-stable return type, got " +
                            signature.returnType.describe() + ".");
                    return std::nullopt;
                }
            }
        }

        if (signature.returnType.isView()) {
            std::optional<size_t> sourceParam;
            for (size_t i = 0; i < signature.paramTypes.size(); ++i) {
                if (!canSourceViewReturnFromParam(signature.returnType, signature.paramTypes[i])) {
                    continue;
                }
                if (sourceParam.has_value()) {
                    pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, "view-returning contracts must match exactly one view parameter source.");
                    return std::nullopt;
                }
                sourceParam = i;
            }
            if (!sourceParam.has_value()) {
                pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, "view-returning contracts must match exactly one view parameter source.");
                return std::nullopt;
            }
            signature.viewReturnSourceParam = sourceParam;
        }

        if (!typeDiagnostics.empty()) {
            for (const auto& diagnostic : typeDiagnostics) {
                pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, diagnostic.message);
            }
            return std::nullopt;
        }

        return signature;
    } catch (const DiagnosticError& error) {
        for (const auto& diagnostic : error.diagnostics()) {
            pushContractDiagnostic(diagnostics, configPath, dependencyRoot, itemName, diagnostic.message);
        }
        return std::nullopt;
    }
}

} // namespace workspace_detail

} // namespace claw::workspace
