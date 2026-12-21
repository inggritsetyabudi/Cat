#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <utility>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

ProjectLoader::ExportSummary ProjectLoader::buildExportSummary(const LoadedUnit& unit) {
    const std::string key = unit.path.string();
    const auto cached = exportCache.find(key);
    if (cached != exportCache.end()) {
        return cached->second;
    }

    ExportSummary summary;
    if (!unit.ast || isWorkspaceEntrySource(unit.path)) {
        exportCache[key] = summary;
        return summary;
    }

    TypeCatalog catalog = buildExportTypeCatalog(unit);
    std::vector<Diagnostic> diagnostics;

    for (const auto& decl : unit.ast->declarations) {
        if (!decl->isShared) {
            continue;
        }

        if (auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
            ImportedBinding binding;
            binding.name = fn->name;
            binding.kind = SymbolKind::Function;

            FunctionSignature signature;
            signature.isExternal = true;
            signature.typeParams = fn->typeParams;
            const std::unordered_set<std::string> fnTypeParams(
                fn->typeParams.begin(), fn->typeParams.end());
            for (const auto& bound : fn->bounds) {
                BoundInfo info;
                info.param = bound.param;
                info.contract = bound.contract;
                for (const auto& arg : bound.contractArgs) {
                    info.contractArgs.push_back(
                        catalog.resolveType(arg.get(), fnTypeParams, &diagnostics));
                }
                signature.bounds.push_back(std::move(info));
            }
            for (const auto& param : fn->params) {
                signature.paramTypes.push_back(catalog.resolveType(param.type.get(), fnTypeParams, &diagnostics));
            }
            signature.returnType = fn->returnType
                ? catalog.resolveType(fn->returnType.get(), fnTypeParams, &diagnostics)
                : makePlainResolvedType("Unit");
            populateFunctionScopeMetadata(signature);
            // Defining module qualifies the identity, matching the MIR
            // linkage symbol; import aliases must not rewrite it.
            signature.identity =
                (unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>")) +
                "::" + fn->name;
            binding.functionSignature = std::move(signature);
            summary.sharedItems[fn->name] = std::move(binding);
            continue;
        }

        if (auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
            ImportedBinding binding;
            binding.name = shape->name;
            binding.kind = SymbolKind::Shape;
            binding.nominalIdentity = nominalTypeIdentity(unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>"), shape->name);

            ShapeInfo info;
            for (const auto& annotation : shape->annotations) {
                if (annotation.name == "derive") {
                    info.derivedContracts = annotation.args;
                }
            }
            info.isViewShape = shape->isViewShape;
            info.scopeParamName = shape->scopeParamName;
            info.typeParams = shape->typeParams;
            std::unordered_set<std::string> localTypeParams(shape->typeParams.begin(), shape->typeParams.end());
            for (const auto& field : shape->fields) {
                info.fields[field.name] = catalog.resolveType(field.type.get(), localTypeParams, &diagnostics);
                info.fieldOrder.push_back(field.name);
            }
            binding.shapeInfo = std::move(info);
            summary.sharedItems[shape->name] = std::move(binding);
            continue;
        }

        if (auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
            ImportedBinding binding;
            binding.name = choice->name;
            binding.kind = SymbolKind::Choice;
            binding.nominalIdentity = isBuiltinChoiceTemplateDecl(*choice)
                ? std::string{}
                : nominalTypeIdentity(unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>"), choice->name);

            ChoiceInfo info;
            for (const auto& annotation : choice->annotations) {
                if (annotation.name == "derive") {
                    info.derivedContracts = annotation.args;
                }
            }
            info.typeParams = choice->typeParams;
            std::unordered_set<std::string> localTypeParams(choice->typeParams.begin(), choice->typeParams.end());
            for (const auto& variant : choice->variants) {
                ChoiceVariantInfo variantInfo;
                for (const auto& payload : variant.payloads) {
                    variantInfo.payloadTypes.push_back(catalog.resolveType(payload.type.get(), localTypeParams, &diagnostics));
                }
                info.variants[variant.tag] = std::move(variantInfo);
                info.variantOrder.push_back(variant.tag);
            }
            binding.choiceInfo = std::move(info);
            summary.sharedItems[choice->name] = std::move(binding);
        }
    }

    attachDiagnosticPath(&diagnostics, unit.path);
    if (!diagnostics.empty()) {
        throwDiagnostics(std::move(diagnostics));
    }

    exportCache[key] = summary;
    return summary;
}

} // namespace claw::workspace
