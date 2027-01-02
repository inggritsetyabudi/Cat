#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_semantic/type_checking/drop_replace_summary.h"

#include <functional>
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

    // Whole-value may-replace summaries for every body
    // in this module (integrasi70), to a fixpoint over
    // the proven summaries of the callees this module
    // imports, so an exported helper that only mutates
    // fields proves exact in the importer and one that
    // replaces whole still reports CAT0109 in a `drop`
    // there. Stamped on each exported signature below;
    // the same walker reports `drop` bodies in sema.
    const DropReplaceSummaries dropReplaceSummaries =
        computeDropReplaceSummaries(
            unit.ast.get(),
            dropReplaceContextFromImports(
                unit.importedBindings));
    const auto stampMayReplace =
        [&dropReplaceSummaries](FunctionSignature& signature,
                                const FnDecl* fn) {
            if (!fn || !fn->body) {
                return;
            }
            const auto found =
                dropReplaceSummaries.byDecl.find(fn);
            if (found == dropReplaceSummaries.byDecl.end()) {
                return;
            }
            signature.mayReplaceParams = found->second;
            signature.mayReplaceProven = true;
        };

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
    std::unordered_set<std::string> staticPoolNames;
    for (const auto& decl : unit.ast->declarations) {
        if (const auto* stat = dynamic_cast<const StaticDecl*>(decl.get())) {
            staticNames.insert(stat->name);
            if (stat->type &&
                canonicalTypeName(stat->type->name) == "Pool" &&
                stat->type->viewKind.empty()) {
                staticPoolNames.insert(stat->name);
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
            name == "Equal" || name == "Send" || name == "Sync" ||
            name == "Drop") {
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
            name == "Equal" || name == "Drop") {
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

    // Borrow-provenance walk context: declaration patterns
    // for every sibling (shared or private), shape fields,
    // contracts, and imported callables, so an exported
    // signature can carry a symbolic return equation the
    // importer re-evaluates per instantiation. Patterns are
    // resolved syntactically (the export catalog only knows
    // shared shapes; a private shape in a body must still
    // pattern-match, and an unresolvable pattern simply
    // keeps the walk conservative).
    BorrowWalkContext walkContext;
    walkContext.moduleName = moduleName;
    walkContext.statics = staticNames;
    walkContext.staticPools = staticPoolNames;
    for (const auto& binding : unit.importedBindings) {
        if (!binding.nominalIdentity.empty()) {
            walkContext.typeIdentities[binding.name] =
                binding.nominalIdentity;
        }
    }
    for (const auto& decl : unit.ast->declarations) {
        if (const auto* shape =
                dynamic_cast<const ShapeDecl*>(decl.get())) {
            walkContext.typeIdentities[shape->name] =
                nominalTypeIdentity(moduleName, shape->name);
        } else if (const auto* choice =
                       dynamic_cast<const ChoiceDecl*>(decl.get())) {
            if (!isBuiltinChoiceTemplateDecl(*choice)) {
                walkContext.typeIdentities[choice->name] =
                    nominalTypeIdentity(moduleName, choice->name);
            }
        }
    }
    const std::function<ResolvedType(
        const TypeNode*, const std::unordered_set<std::string>&,
        const std::optional<ResolvedType>&)>
        patternOf = [&](const TypeNode* node,
                        const std::unordered_set<std::string>& params,
                        const std::optional<ResolvedType>& selfPattern)
        -> ResolvedType {
        ResolvedType pattern;
        if (!node) {
            pattern.name = "Unit";
            pattern.category = TypeCategory::Plain;
            return pattern;
        }
        if (node->name == "Self" && selfPattern.has_value()) {
            pattern = *selfPattern;
            if (!node->viewKind.empty()) {
                pattern.viewKind = node->viewKind;
                pattern.category = TypeCategory::View;
            }
            return pattern;
        }
        pattern.name = node->isTuple
            ? "Tuple"
            : canonicalTypeName(node->name);
        pattern.isGeneric = params.contains(node->name);
        const auto identity =
            walkContext.typeIdentities.find(node->name);
        if (identity != walkContext.typeIdentities.end() &&
            !pattern.isGeneric) {
            pattern.nominalIdentity = identity->second;
        }
        pattern.viewKind = node->viewKind;
        pattern.scopeName = node->scopeName;
        pattern.viewScope = node->viewScope;
        pattern.category = !node->viewKind.empty()
            ? TypeCategory::View
            : TypeCategory::Owned;
        for (const auto& param : node->params) {
            pattern.params.push_back(
                patternOf(param.get(), params, selfPattern));
        }
        if (node->isFnType && node->fnReturnType) {
            pattern.params.push_back(patternOf(
                node->fnReturnType.get(), params, selfPattern));
        }
        return pattern;
    };
    const auto patternBounds =
        [&](const std::vector<TypeBound>& bounds,
            const std::unordered_set<std::string>& params,
            const std::optional<ResolvedType>& selfPattern) {
            std::vector<BoundInfo> resolved;
            for (const auto& bound : bounds) {
                BoundInfo info;
                info.param = bound.param;
                info.contract = bound.contract;
                info.contractIdentity =
                    contractIdentityFor(bound.contract);
                for (const auto& arg : bound.contractArgs) {
                    info.contractArgs.push_back(
                        patternOf(arg.get(), params, selfPattern));
                }
                resolved.push_back(std::move(info));
            }
            return resolved;
        };
    for (const auto& decl : unit.ast->declarations) {
        if (const auto* stat =
                dynamic_cast<const StaticDecl*>(decl.get())) {
            if (stat->type) {
                walkContext.staticPatterns[stat->name] =
                    patternOf(stat->type.get(), {}, std::nullopt);
            }
        }
    }
    for (const auto& decl : unit.ast->declarations) {
        if (const auto* shape =
                dynamic_cast<const ShapeDecl*>(decl.get())) {
            BorrowShapeInfo info;
            info.typeParams = shape->typeParams;
            info.nominalIdentity =
                nominalTypeIdentity(moduleName, shape->name);
            const std::unordered_set<std::string> params(
                shape->typeParams.begin(), shape->typeParams.end());
            for (const auto& field : shape->fields) {
                info.fields[field.name] =
                    patternOf(field.type.get(), params, std::nullopt);
            }
            walkContext.shapes[shape->name] = info;
            walkContext.shapes[info.nominalIdentity] = info;
        } else if (const auto* choice =
                       dynamic_cast<const ChoiceDecl*>(decl.get())) {
            if (!isBuiltinChoiceTemplateDecl(*choice)) {
                BorrowChoiceInfo info;
                info.typeParams = choice->typeParams;
                info.nominalIdentity =
                    nominalTypeIdentity(moduleName, choice->name);
                const std::unordered_set<std::string> params(
                    choice->typeParams.begin(),
                    choice->typeParams.end());
                for (const auto& variant : choice->variants) {
                    std::vector<ResolvedType> payloads;
                    for (const auto& payload : variant.payloads) {
                        payloads.push_back(patternOf(
                            payload.type.get(), params,
                            std::nullopt));
                    }
                    info.variants.push_back(std::move(payloads));
                }
                walkContext.choices[choice->name] = info;
                walkContext.choices[info.nominalIdentity] = info;
            }
        } else if (const auto* contract =
                       dynamic_cast<const ContractDecl*>(decl.get())) {
            BorrowContract info;
            info.name = contract->name;
            info.identity = moduleName + "::" + contract->name;
            info.typeParams = contract->typeParams;
            std::unordered_set<std::string> params(
                contract->typeParams.begin(),
                contract->typeParams.end());
            ResolvedType selfPattern;
            selfPattern.name = "Self";
            selfPattern.category = TypeCategory::Owned;
            selfPattern.isGeneric = true;
            for (const auto& method : contract->methods) {
                BorrowContractMethod methodInfo;
                std::unordered_set<std::string> methodParams = params;
                for (const auto& param : method->typeParams) {
                    methodParams.insert(param);
                }
                for (const auto& param : method->params) {
                    if (param.isSelf) {
                        methodInfo.hasSelf = true;
                    } else {
                        methodInfo.paramPatterns.push_back(patternOf(
                            param.type.get(), methodParams,
                            selfPattern));
                    }
                }
                methodInfo.returnPattern = patternOf(
                    method->returnType.get(), methodParams,
                    selfPattern);
                if (isRefMutSpanType(methodInfo.returnPattern)) {
                    methodInfo.returnPattern =
                        plainSpanType(methodInfo.returnPattern);
                    methodInfo.contractRefMutSpanReturn = true;
                }
                info.methods[method->name] = std::move(methodInfo);
            }
            walkContext.contracts[contract->name] = std::move(info);
        }
    }
    for (const auto& binding : unit.importedBindings) {
        if (binding.functionSignature.has_value()) {
            walkContext.importedFunctions[binding.name] =
                *binding.functionSignature;
        }
        if (binding.shapeInfo.has_value()) {
            BorrowShapeInfo info;
            info.typeParams = binding.shapeInfo->typeParams;
            info.fields = binding.shapeInfo->fields;
            info.nominalIdentity = binding.nominalIdentity;
            walkContext.shapes[binding.name] = info;
            if (!binding.nominalIdentity.empty()) {
                walkContext.shapes[binding.nominalIdentity] = info;
            }
        }
        if (binding.choiceInfo.has_value()) {
            BorrowChoiceInfo info;
            info.typeParams = binding.choiceInfo->typeParams;
            info.nominalIdentity = binding.nominalIdentity;
            for (const std::string& variantName :
                 binding.choiceInfo->variantOrder) {
                const auto found =
                    binding.choiceInfo->variants.find(variantName);
                if (found != binding.choiceInfo->variants.end()) {
                    info.variants.push_back(
                        found->second.payloadTypes);
                }
            }
            walkContext.choices[binding.name] = info;
            if (!binding.nominalIdentity.empty()) {
                walkContext.choices[binding.nominalIdentity] = info;
            }
        }
        if (binding.contractInfo.has_value()) {
            BorrowContract info;
            info.name = binding.name;
            info.identity = binding.contractInfo->identity;
            info.typeParams = binding.contractInfo->typeParams;
            for (const auto& [methodName, signature] :
                 binding.contractInfo->methods) {
                BorrowContractMethod methodInfo;
                methodInfo.hasSelf =
                    signature.receiverType.has_value();
                methodInfo.paramPatterns = signature.paramTypes;
                methodInfo.returnPattern = signature.returnType;
                methodInfo.contractRefMutSpanReturn =
                    signature.contractRefMutSpanReturn;
                info.methods[methodName] = std::move(methodInfo);
            }
            walkContext.contracts[binding.name] = std::move(info);
        }
        for (const auto& [methodName, signature] :
             binding.exportedMethods) {
            (void)methodName;
            walkContext.importedMethods.push_back(signature);
        }
        for (const auto& exported : binding.exportedContractImpls) {
            for (const auto& [methodName, signature] :
                 exported.methods) {
                (void)methodName;
                walkContext.importedMethods.push_back(signature);
            }
        }
        if (binding.moduleInfo) {
            for (const auto& [itemName, item] :
                 binding.moduleInfo->exportedItems) {
                if (item.functionSignature.has_value()) {
                    walkContext.moduleFunctions[binding.name]
                                               [itemName] =
                        *item.functionSignature;
                }
            }
        }
    }
    for (const auto& decl : unit.ast->declarations) {
        if (const auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
            BorrowSibling sibling;
            sibling.fn = fn;
            sibling.identity = moduleName + "::" + fn->name;
            sibling.typeParams = fn->typeParams;
            const std::unordered_set<std::string> params(
                fn->typeParams.begin(), fn->typeParams.end());
            sibling.bounds =
                patternBounds(fn->bounds, params, std::nullopt);
            for (const auto& param : fn->params) {
                if (!param.isSelf) {
                    sibling.paramPatterns.push_back(patternOf(
                        param.type.get(), params, std::nullopt));
                }
            }
            sibling.returnPattern = patternOf(
                fn->returnType.get(), params, std::nullopt);
            walkContext.functions[fn->name].push_back(
                std::move(sibling));
        } else if (const auto* impl =
                       dynamic_cast<const ImplementsDecl*>(decl.get())) {
            std::vector<std::string> implTypeParams;
            for (const auto& arg : impl->targetArgs) {
                if (arg->params.empty() && arg->viewKind.empty() &&
                    !arg->isTuple && !arg->isIntegerConst &&
                    !catalog.isBuiltinTypeName(arg->name)) {
                    implTypeParams.push_back(arg->name);
                }
            }
            const std::unordered_set<std::string> params(
                implTypeParams.begin(), implTypeParams.end());
            ResolvedType receiverPattern;
            receiverPattern.name = canonicalTypeName(impl->typeName);
            receiverPattern.category = TypeCategory::Owned;
            const auto identity =
                walkContext.typeIdentities.find(impl->typeName);
            if (identity != walkContext.typeIdentities.end()) {
                receiverPattern.nominalIdentity = identity->second;
            }
            for (const auto& arg : impl->targetArgs) {
                receiverPattern.params.push_back(
                    patternOf(arg.get(), params, std::nullopt));
            }
            for (const auto& method : impl->methods) {
                BorrowSibling sibling;
                sibling.fn = method.get();
                sibling.implType = impl->typeName;
                sibling.identity = moduleName + "::" +
                    impl->typeName + "." + method->name;
                sibling.typeParams = implTypeParams;
                sibling.bounds = patternBounds(
                    impl->bounds, params, receiverPattern);
                sibling.receiverPattern = receiverPattern;
                if (impl->contractName.has_value()) {
                    sibling.contractName = *impl->contractName;
                    sibling.contractIdentity =
                        contractIdentityFor(*impl->contractName);
                    for (const auto& arg : impl->contractArgs) {
                        sibling.contractArgs.push_back(patternOf(
                            arg.get(), params, receiverPattern));
                    }
                }
                for (const auto& param : method->params) {
                    if (!param.isSelf) {
                        sibling.paramPatterns.push_back(patternOf(
                            param.type.get(), params,
                            receiverPattern));
                    }
                }
                sibling.returnPattern = patternOf(
                    method->returnType.get(), params, receiverPattern);
                if (isRefMutSpanType(sibling.returnPattern) &&
                    impl->contractName.has_value()) {
                    // Normalize only the contract-spelled
                    // form (2026-12-27, option A); an
                    // implementation spelling it without
                    // the contract keeps the view pattern
                    // and proves nothing here.
                    const auto contractIt =
                        walkContext.contracts.find(
                            *impl->contractName);
                    if (contractIt != walkContext.contracts.end()) {
                        const auto methodIt =
                            contractIt->second.methods.find(
                                method->name);
                        if (methodIt !=
                                contractIt->second.methods.end() &&
                            methodIt->second
                                .contractRefMutSpanReturn) {
                            sibling.returnPattern = plainSpanType(
                                sibling.returnPattern);
                        }
                    }
                }
                walkContext.methods[impl->typeName + "." +
                                    method->name]
                    .push_back(std::move(sibling));
            }
        }
    }

    for (const auto& decl : unit.ast->declarations) {
        if (!decl->isShared) {
            continue;
        }

        if (auto* fn = dynamic_cast<const FnDecl*>(decl.get())) {
            ImportedBinding binding;
            binding.name = fn->name;
            binding.documentation = fn->documentation;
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
            deriveExportedViewReturnSource(signature, fn, "", walkContext);
            stampMayReplace(signature, fn);
            // Same as exported methods below: the dating
            // metadata travels with the signature, so an
            // imported `@deprecated` share fn warns at the call
            // site (CAT0118) in the importing module and a
            // `@since` one gates on its edition.
            signature.compat = fn->compatMetadata();
            binding.compat = signature.compat;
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
            binding.documentation = shape->documentation;
            binding.kind = SymbolKind::Shape;
            binding.nominalIdentity = nominalTypeIdentity(moduleName, shape->name);

            ShapeInfo info;
            info.compat = shape->compatMetadata();
            binding.compat = info.compat;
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
            // Share fields are public surface: their
            // documentation travels with the shape, in
            // declaration order, ahead of its methods.
            const std::string shapeHeader =
                documentationOwnerHeader("shape", shape->name,
                                         shape->typeParams,
                                         shape->isShared);
            for (const auto& field : shape->fields) {
                if (!field.isShared) {
                    continue;
                }
                binding.exportedMethodDocs.push_back(
                    ExportedMethodDocumentation{
                        field.name,
                        shapeHeader + "\n" +
                            documentationFieldSignature(field),
                        field.documentation,
                        compat::CompatMetadata{},
                        ""});
            }
            binding.shapeInfo = std::move(info);
            summary.sharedItems[shape->name] = std::move(binding);
            continue;
        }

        if (auto* choice = dynamic_cast<const ChoiceDecl*>(decl.get())) {
            ImportedBinding binding;
            binding.name = choice->name;
            binding.documentation = choice->documentation;
            binding.kind = SymbolKind::Choice;
            binding.nominalIdentity = isBuiltinChoiceTemplateDecl(*choice)
                ? std::string{}
                : nominalTypeIdentity(moduleName, choice->name);

            ChoiceInfo info;
            info.compat = choice->compatMetadata();
            binding.compat = info.compat;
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
            // Every variant of a share choice is public
            // surface: documentation travels with the choice,
            // in declaration order, ahead of its methods.
            const std::string choiceHeader =
                documentationOwnerHeader("choice", choice->name,
                                         choice->typeParams,
                                         choice->isShared);
            for (const auto& variant : choice->variants) {
                binding.exportedMethodDocs.push_back(
                    ExportedMethodDocumentation{
                        variant.tag,
                        choiceHeader + "\n" +
                            documentationVariantSignature(variant),
                        variant.documentation,
                        compat::CompatMetadata{},
                        ""});
            }
            binding.choiceInfo = std::move(info);
            summary.sharedItems[choice->name] = std::move(binding);
            continue;
        }

        if (auto* contract = dynamic_cast<const ContractDecl*>(decl.get())) {
            // `share contract` exports the contract itself (ratified design decision,
            // 2026-12-22): importers name it in bounds and
            // implement it for their own types. Method signatures
            // resolve against the export catalog, so a signature
            // naming a private type fails closed instead of
            // leaking it.
            ImportedBinding binding;
            binding.name = contract->name;
            binding.documentation = contract->documentation;
            binding.kind = SymbolKind::Contract;

            ContractInfo info;
            info.compat = contract->compatMetadata();
            binding.compat = info.compat;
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
                signature.compat = method->compatMetadata();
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
                if (isRefMutSpanType(signature.returnType)) {
                    // The exported contract signature
                    // carries the writable proof exactly
                    // as the local one does (2026-12-27,
                    // option A), so an importer's generic
                    // dispatch stores through the Span.
                    signature.returnType =
                        plainSpanType(signature.returnType);
                    signature.contractRefMutSpanReturn = true;
                    signature.viewReturnProvenWritableSpan = true;
                }
                populateFunctionScopeMetadata(signature);
                deriveExportedViewReturnSource(signature, nullptr, "", walkContext);
                signature.compat = method->compatMetadata();
                info.methods[method->name] = signature;
                info.methodOrder.push_back(method->name);
                // Contract methods are the contract's public
                // surface: documentation travels with it, in
                // declaration order, ahead of any
                // implementation methods attached below.
                binding.exportedMethodDocs.push_back(
                    ExportedMethodDocumentation{
                        method->name,
                        documentationOwnerHeader(
                            "contract", contract->name,
                            contract->typeParams,
                            contract->isShared) +
                            "\n" +
                            documentationMethodSignature(*method),
                        method->documentation,
                        method->compatMetadata(),
                        ""});
            }
            binding.contractInfo = std::move(info);
            summary.sharedItems[contract->name] = std::move(binding);
        }
    }

    // Export the `share fn` methods of a shared shape's or
    // shared choice's inherent implements blocks with the type
    // (PRD section 1: from another module construction is
    // `Point.new(...)`, and the methods a type offers its users
    // are part of its shared surface).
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
        // its shared shape/choice, and only its `share fn`
        // methods travel.
        std::vector<std::string> attachItems;
        const auto targetIt = summary.sharedItems.find(impl->typeName);
        const bool targetIsSharedType =
            targetIt != summary.sharedItems.end() &&
            (targetIt->second.kind == SymbolKind::Shape ||
             targetIt->second.kind == SymbolKind::Choice);
        if (targetIsSharedType) {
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
            if (isRefMutSpanType(signature.returnType) &&
                isContractImpl) {
                // Same gate as local registration: the
                // exported implementation signature
                // normalizes only when its contract
                // (local or imported) spells the form.
                const auto contractIt =
                    walkContext.contracts.find(*impl->contractName);
                if (contractIt != walkContext.contracts.end()) {
                    const auto methodIt =
                        contractIt->second.methods.find(method->name);
                    if (methodIt !=
                            contractIt->second.methods.end() &&
                        methodIt->second.contractRefMutSpanReturn) {
                        signature.returnType =
                            plainSpanType(signature.returnType);
                        signature.contractRefMutSpanReturn = true;
                        signature.viewReturnProvenWritableSpan =
                            true;
                    }
                }
            }
            populateFunctionScopeMetadata(signature);
            deriveExportedViewReturnSource(signature, method.get(), impl->typeName, walkContext);
            stampMayReplace(signature, method.get());
            signature.compat = method->compatMetadata();
            signature.identity =
                moduleName + "::" + impl->typeName + "." + method->name;
            // The method's documentation travels with its
            // owner(s), in declaration order, so `claw doc`
            // on an importer or a library gate renders it
            // exactly as the defining module does. A generic
            // or contract block spells its `implements`
            // header (target arguments and bound clause)
            // above the method line.
            std::string docSignature =
                documentationMethodSignature(*method);
            if (documentationImplementsHeaderNeeded(*impl)) {
                docSignature =
                    documentationImplementsHeader(*impl) + "\n" +
                    docSignature;
            }
            if (isContractImpl) {
                exported.methods[method->name] = std::move(signature);
                // A contract implementation's documentation
                // attaches to its shared type, or to its
                // shared contract when the type is not a
                // shared item -- the same primary owner the
                // defining module renders under, so a gate
                // re-exporting both shows it once, identically.
                const std::string docOwner =
                    targetIsSharedType
                        ? impl->typeName
                        : attachItems.front();
                summary.sharedItems[docOwner]
                    .exportedMethodDocs.push_back(
                        ExportedMethodDocumentation{
                            method->name,
                            docSignature,
                            method->documentation,
                            method->compatMetadata(),
                            method->name + " (" +
                                *impl->contractName + ")"});
            } else {
                auto& owner = summary.sharedItems[impl->typeName];
                owner.exportedMethods[method->name] =
                    std::move(signature);
                owner.exportedMethodDocs.push_back(
                    ExportedMethodDocumentation{
                        method->name,
                        docSignature,
                        method->documentation,
                        method->compatMetadata(),
                        ""});
            }
        }

        if (isContractImpl) {
            for (const auto& item : attachItems) {
                summary.sharedItems[item].exportedContractImpls.push_back(
                    exported);
            }
        }
    }

    // Library root gate: `share import` re-exports join the
    // public surface under their (possibly aliased) names.
    // A duplicate public name is an error, never an overwrite.
    if (unit.isLibraryRoot && unit.ast) {
        for (const auto& imp : unit.ast->imports) {
            if (!imp.isShared) continue;
            std::vector<std::string> names;
            if (!imp.items.empty()) {
                for (const auto& item : imp.items)
                    names.push_back(item.alias.empty() ? item.name
                                                       : item.alias);
            } else if (!imp.alias.empty()) {
                names.push_back(imp.alias);
            } else {
                const size_t dot = imp.modulePath.rfind('.');
                names.push_back(dot == std::string::npos
                                    ? imp.modulePath
                                    : imp.modulePath.substr(dot + 1));
            }
            for (const auto& name : names) {
                const ImportedBinding* found = nullptr;
                for (const auto& binding : unit.importedBindings) {
                    if (binding.name == name) { found = &binding; break; }
                }
                if (!found) continue;
                if (summary.sharedItems.find(name) !=
                    summary.sharedItems.end()) {
                    Diagnostic diagnostic;
                    diagnostic.stage = "module";
                    diagnostic.message =
                        "Duplicate public name '" + name +
                        "' in library root lib.cat: it is both "
                        "declared/re-exported more than once. Hint: "
                        "rename one with `as`, or remove the "
                        "duplicate `share import`.";
                    diagnostic.span = imp.span;
                    diagnostics.push_back(std::move(diagnostic));
                    continue;
                }
                summary.sharedItems[name] = *found;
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
