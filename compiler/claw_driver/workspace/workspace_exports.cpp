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
                if (field.isShared) {
                    info.sharedFields.insert(field.name);
                }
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

    // Export the `share fn` methods of a shared shape's inherent
    // implements blocks with the shape (PRD section 1: from another
    // module construction is `Point.new(...)`, and the methods a
    // shape offers its users are part of its shared surface).
    // Non-shared methods stay module-local, and contract
    // implementations are not exported here: cross-module contract
    // export is still an open decision, not silently half-done.
    const std::string moduleName =
        unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>");
    for (const auto& decl : unit.ast->declarations) {
        const auto* impl = dynamic_cast<const ImplementsDecl*>(decl.get());
        if (!impl || impl->contractName.has_value()) {
            continue;
        }
        const auto shapeIt = summary.sharedItems.find(impl->typeName);
        if (shapeIt == summary.sharedItems.end() ||
            shapeIt->second.kind != SymbolKind::Shape) {
            continue;
        }
        std::vector<std::string> implTypeParams;
        for (const auto& arg : impl->targetArgs) {
            if (arg->params.empty() && arg->viewKind.empty() &&
                !arg->isTuple && !arg->isIntegerConst &&
                !catalog.isBuiltinTypeName(arg->name)) {
                implTypeParams.push_back(arg->name);
            }
        }
        const std::unordered_set<std::string> implParamSet(
            implTypeParams.begin(), implTypeParams.end());
        ResolvedType targetType;
        targetType.name = impl->typeName;
        targetType.category = TypeCategory::Owned;
        targetType.nominalIdentity = shapeIt->second.nominalIdentity;
        for (const auto& arg : impl->targetArgs) {
            targetType.params.push_back(
                catalog.resolveType(arg.get(), implParamSet, &diagnostics));
        }
        for (const auto& method : impl->methods) {
            if (!method->isShared) {
                continue;
            }
            FunctionSignature signature;
            signature.isExternal = true;
            signature.typeParams = implTypeParams;
            for (const auto& bound : impl->bounds) {
                BoundInfo info;
                info.param = bound.param;
                info.contract = bound.contract;
                for (const auto& arg : bound.contractArgs) {
                    info.contractArgs.push_back(
                        catalog.resolveType(arg.get(), implParamSet, &diagnostics));
                }
                signature.bounds.push_back(std::move(info));
            }
            for (const auto& param : method->params) {
                if (param.isSelf) {
                    ResolvedType receiver = targetType;
                    const std::string vk = param.type ? param.type->viewKind : "";
                    if (!vk.empty()) {
                        receiver.viewKind = vk;
                        receiver.category = TypeCategory::View;
                    }
                    signature.receiverType = receiver;
                } else {
                    ResolvedType paramType =
                        catalog.resolveType(param.type.get(), implParamSet, &diagnostics);
                    if (paramType.name == "Self") {
                        const std::string vk = paramType.viewKind;
                        paramType = targetType;
                        if (!vk.empty()) {
                            paramType.viewKind = vk;
                            paramType.category = TypeCategory::View;
                        }
                    }
                    signature.paramTypes.push_back(std::move(paramType));
                }
            }
            signature.returnType = method->returnType
                ? catalog.resolveType(method->returnType.get(), implParamSet, &diagnostics)
                : makePlainResolvedType("Unit");
            if (signature.returnType.name == "Self") {
                const std::string vk = signature.returnType.viewKind;
                signature.returnType = targetType;
                if (!vk.empty()) {
                    signature.returnType.viewKind = vk;
                    signature.returnType.category = TypeCategory::View;
                }
            }
            populateFunctionScopeMetadata(signature);
            signature.isDeprecated = method->hasAnnotation("deprecated");
            signature.identity =
                moduleName + "::" + impl->typeName + "." + method->name;
            shapeIt->second.exportedMethods[method->name] = std::move(signature);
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
