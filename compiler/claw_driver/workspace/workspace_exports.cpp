#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <unordered_set>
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
    const std::string moduleName =
        unit.ast && !unit.ast->name.empty() ? unit.ast->name : std::string("<unknown>");

    // Contract identity is the defining module plus the contract
    // name (`src.lib::Greeter`); builtin contracts are
    // `builtin::Show` and friends. A bound or implementation that
    // crosses a module boundary carries the identity, so an import
    // alias matches the contract itself and a same-spelled
    // contract from another module does not.
    std::unordered_map<std::string, bool> localContracts;
    for (const auto& decl : unit.ast->declarations) {
        if (const auto* contract = dynamic_cast<const ContractDecl*>(decl.get())) {
            localContracts[contract->name] = contract->isShared;
        }
    }
    std::unordered_set<std::string> staticNames;
    for (const auto& decl : unit.ast->declarations) {
        if (const auto* stat = dynamic_cast<const StaticDecl*>(decl.get())) {
            staticNames.insert(stat->name);
        }
    }
    BorrowSiblingRegistry siblingMethods;
    BorrowSiblingRegistry siblingFunctions;
    BorrowShapeFields shapeFields;
    for (const auto& decl : unit.ast->declarations) {
        if (const auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
            siblingFunctions[fn->name].push_back(BorrowSibling{fn, {}});
        } else if (const auto* impl =
                       dynamic_cast<const ImplementsDecl*>(decl.get())) {
            for (const auto& method : impl->methods) {
                siblingMethods[impl->typeName + "." + method->name]
                    .push_back(BorrowSibling{method.get(), impl->typeName});
            }
        } else if (const auto* shape =
                       dynamic_cast<const ShapeDecl*>(decl.get())) {
            for (const auto& field : shape->fields) {
                std::pair<std::string, std::string> heads;
                if (field.type) {
                    heads.first = field.type->name;
                    if (!field.type->params.empty() &&
                        field.type->params.front()) {
                        heads.second = field.type->params.front()->name;
                    }
                }
                shapeFields[shape->name][field.name] = heads;
            }
        }
    }
    std::unordered_map<std::string, std::string> importedContracts;
    std::unordered_set<std::string> importedTypes;
    for (const auto& binding : unit.importedBindings) {
        if (binding.kind == SymbolKind::Contract &&
            binding.contractInfo.has_value()) {
            importedContracts[binding.name] = binding.contractInfo->identity;
        }
        if (binding.kind == SymbolKind::Shape ||
            binding.kind == SymbolKind::Choice) {
            importedTypes.insert(binding.name);
        }
    }
    const auto contractIdentityFor =
        [&](const std::string& name) -> std::string {
        if (name == "Show" || name == "Default" || name == "Hash" ||
            name == "Equal" || name == "Send" || name == "Sync") {
            return "builtin::" + name;
        }
        const auto imported = importedContracts.find(name);
        if (imported != importedContracts.end()) {
            return imported->second;
        }
        if (localContracts.contains(name)) {
            return moduleName + "::" + name;
        }
        return {};
    };
    // An implementation may only travel when its contract is
    // nameable by the importer: builtin, imported (shared at its
    // origin by construction), or a local `share contract`. A
    // private local contract must not leak through a shared shape.
    const auto contractExportable = [&](const std::string& name) {
        if (name == "Show" || name == "Default" || name == "Hash" ||
            name == "Equal") {
            return true;
        }
        if (importedContracts.contains(name)) {
            return true;
        }
        const auto local = localContracts.find(name);
        return local != localContracts.end() && local->second;
    };
    const auto resolveBounds =
        [&](const std::vector<TypeBound>& bounds,
            const std::unordered_set<std::string>& typeParams) {
            std::vector<BoundInfo> resolved;
            for (const auto& bound : bounds) {
                BoundInfo info;
                info.param = bound.param;
                info.contract = bound.contract;
                info.contractIdentity = contractIdentityFor(bound.contract);
                for (const auto& arg : bound.contractArgs) {
                    info.contractArgs.push_back(
                        catalog.resolveType(arg.get(), typeParams, &diagnostics));
                }
                resolved.push_back(std::move(info));
            }
            return resolved;
        };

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
            signature.bounds = resolveBounds(fn->bounds, fnTypeParams);
            for (const auto& param : fn->params) {
                signature.paramTypes.push_back(catalog.resolveType(param.type.get(), fnTypeParams, &diagnostics));
            }
            signature.returnType = fn->returnType
                ? catalog.resolveType(fn->returnType.get(), fnTypeParams, &diagnostics)
                : makePlainResolvedType("Unit");
            populateFunctionScopeMetadata(signature);
            deriveExportedViewReturnSource(signature, fn, "", staticNames, siblingMethods, siblingFunctions, shapeFields);
            // Same as exported methods below: an imported
            // `@deprecated` share fn warns at the call site
            // (CAT0118) in the importing module.
            signature.isDeprecated = fn->hasAnnotation("deprecated");
            // Defining module qualifies the identity, matching the MIR
            // linkage symbol; import aliases must not rewrite it.
            signature.identity = moduleName + "::" + fn->name;
            binding.functionSignature = std::move(signature);
            summary.sharedItems[fn->name] = std::move(binding);
            continue;
        }

        if (auto* shape = dynamic_cast<const ShapeDecl*>(decl.get())) {
            ImportedBinding binding;
            binding.name = shape->name;
            binding.kind = SymbolKind::Shape;
            binding.nominalIdentity = nominalTypeIdentity(moduleName, shape->name);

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
                : nominalTypeIdentity(moduleName, choice->name);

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
            continue;
        }

        if (auto* contract = dynamic_cast<const ContractDecl*>(decl.get())) {
            // `share contract` exports the contract itself (Setya,
            // 2026-12-22): importers name it in bounds and
            // implement it for their own types. Method signatures
            // resolve against the export catalog, so a signature
            // naming a private type fails closed instead of
            // leaking it.
            ImportedBinding binding;
            binding.name = contract->name;
            binding.kind = SymbolKind::Contract;

            ContractInfo info;
            info.name = contract->name;
            info.identity = moduleName + "::" + contract->name;
            info.typeParams = contract->typeParams;
            std::unordered_set<std::string> typeParams(
                contract->typeParams.begin(), contract->typeParams.end());
            typeParams.insert("Self");
            for (const auto& method : contract->methods) {
                FunctionSignature signature;
                signature.isExternal = true;
                signature.typeParams = method->typeParams;
                std::unordered_set<std::string> methodTypeParams = typeParams;
                for (const auto& param : method->typeParams) {
                    methodTypeParams.insert(param);
                }
                signature.bounds = resolveBounds(method->bounds, methodTypeParams);
                signature.contractName = contract->name;
                signature.contractIdentity = info.identity;
                for (const auto& param : method->params) {
                    if (param.isSelf) {
                        ResolvedType selfType = makePlainResolvedType("Self");
                        selfType.category = TypeCategory::Owned;
                        selfType.isGeneric = true;
                        const std::string vk =
                            param.type ? param.type->viewKind : "";
                        if (!vk.empty()) {
                            selfType.viewKind = vk;
                            selfType.category = TypeCategory::View;
                        }
                        signature.receiverType = selfType;
                    } else {
                        signature.paramTypes.push_back(catalog.resolveType(
                            param.type.get(), methodTypeParams, &diagnostics));
                    }
                }
                signature.returnType = method->returnType
                    ? catalog.resolveType(method->returnType.get(),
                                          methodTypeParams, &diagnostics)
                    : makePlainResolvedType("Unit");
                populateFunctionScopeMetadata(signature);
                deriveExportedViewReturnSource(signature, nullptr, "", staticNames, siblingMethods, siblingFunctions, shapeFields);
                signature.isDeprecated = method->hasAnnotation("deprecated");
                info.methods[method->name] = signature;
                info.methodOrder.push_back(method->name);
            }
            binding.contractInfo = std::move(info);
            summary.sharedItems[contract->name] = std::move(binding);
        }
    }

    // Export the `share fn` methods of a shared shape's inherent
    // implements blocks with the shape (PRD section 1: from another
    // module construction is `Point.new(...)`, and the methods a
    // shape offers its users are part of its shared surface).
    // Non-shared methods stay module-local. Manual contract
    // implementations export as one unit with their shared
    // shape/choice and/or their shared contract, so an importer
    // can call the methods and prove bounds; the orphan rule
    // still decides where an implementation may be written.
    for (const auto& decl : unit.ast->declarations) {
        const auto* impl = dynamic_cast<const ImplementsDecl*>(decl.get());
        if (!impl) {
            continue;
        }
        const bool isContractImpl = impl->contractName.has_value();
        if (isContractImpl && !contractExportable(*impl->contractName)) {
            continue;
        }

        // Where this block attaches for export: the shared
        // shape/choice it implements, the shared contract it
        // implements, or both. An inherent block attaches only to
        // its shared shape, and only its `share fn` methods travel.
        std::vector<std::string> attachItems;
        const auto targetIt = summary.sharedItems.find(impl->typeName);
        const bool targetIsSharedType =
            targetIt != summary.sharedItems.end() &&
            (targetIt->second.kind == SymbolKind::Shape ||
             targetIt->second.kind == SymbolKind::Choice);
        if (targetIsSharedType &&
            (isContractImpl || targetIt->second.kind == SymbolKind::Shape)) {
            attachItems.push_back(impl->typeName);
        }
        if (isContractImpl) {
            const auto local = localContracts.find(*impl->contractName);
            if (local != localContracts.end() && local->second) {
                attachItems.push_back(*impl->contractName);
            }
        }
        if (attachItems.empty()) {
            continue;
        }
        // The target must be nameable by the importer too: a
        // private local shape must not leak through a shared
        // contract, exactly as a private contract must not leak
        // through a shared shape.
        if (isContractImpl && !targetIsSharedType &&
            !importedTypes.contains(impl->typeName) &&
            !catalog.isBuiltinTypeName(impl->typeName)) {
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
        targetType.nominalIdentity = catalog.nominalIdentityFor(impl->typeName);
        std::vector<ResolvedType> targetArgs;
        for (const auto& arg : impl->targetArgs) {
            targetArgs.push_back(
                catalog.resolveType(arg.get(), implParamSet, &diagnostics));
            targetType.params.push_back(targetArgs.back());
        }
        const std::vector<BoundInfo> implBounds =
            resolveBounds(impl->bounds, implParamSet);

        ExportedContractImpl exported;
        if (isContractImpl) {
            exported.impl.targetName = impl->typeName;
            exported.impl.targetIdentity = targetType.nominalIdentity;
            exported.impl.targetArgs = targetArgs;
            exported.impl.typeParams = implTypeParams;
            exported.impl.contractName = *impl->contractName;
            exported.impl.contractIdentity =
                contractIdentityFor(*impl->contractName);
            for (const auto& arg : impl->contractArgs) {
                exported.impl.contractArgs.push_back(
                    catalog.resolveType(arg.get(), implParamSet, &diagnostics));
            }
            exported.impl.bounds = implBounds;
            exported.impl.span = impl->span;
            exported.impl.identity =
                moduleName + "::impl::" +
                (exported.impl.targetIdentity.empty()
                     ? exported.impl.targetName
                     : exported.impl.targetIdentity);
            for (const auto& arg : exported.impl.targetArgs) {
                exported.impl.identity += "[" + arg.describe() + "]";
            }
            exported.impl.identity +=
                " with " + exported.impl.contractIdentity;
            for (const auto& arg : exported.impl.contractArgs) {
                exported.impl.identity += "[" + arg.describe() + "]";
            }
        }

        for (const auto& method : impl->methods) {
            if (!isContractImpl && !method->isShared) {
                continue;
            }
            FunctionSignature signature;
            signature.isExternal = true;
            signature.typeParams = implTypeParams;
            signature.bounds = implBounds;
            if (isContractImpl) {
                signature.contractName = *impl->contractName;
                signature.contractIdentity =
                    contractIdentityFor(*impl->contractName);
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
            deriveExportedViewReturnSource(signature, method.get(), impl->typeName, staticNames, siblingMethods, siblingFunctions, shapeFields);
            signature.isDeprecated = method->hasAnnotation("deprecated");
            signature.identity =
                moduleName + "::" + impl->typeName + "." + method->name;
            if (isContractImpl) {
                exported.methods[method->name] = std::move(signature);
            } else {
                summary.sharedItems[impl->typeName]
                    .exportedMethods[method->name] = std::move(signature);
            }
        }

        if (isContractImpl) {
            for (const auto& item : attachItems) {
                summary.sharedItems[item].exportedContractImpls.push_back(
                    exported);
            }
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
