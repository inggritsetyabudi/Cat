#include "semantic/type_checking/sema/sema_internal.h"

#include "frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>
#include <unordered_set>

namespace claw::frontend {

using namespace sema_detail;

namespace {

// A user type declaration may not reuse a built-in type name: the
// built-in meaning (String, Int32, Vec, ...) would silently change for
// the whole module. The exceptions are an explicit `choice
// Result[T, E]` / `choice Maybe[T]` declaration, which is the tested
// way to spell the built-in outcome choices themselves, and the
// injected `choice ArenaError` itself (exactly the three payload-less
// cases); a user `choice ArenaError` with any other shape is still
// rejected, and spelling the exact built-in changes nothing.
bool isReservedBuiltinTypeDecl(
    const TypeCatalog& typeCatalog,
    const std::string& name,
    const ChoiceDecl* choice) {
    if (!typeCatalog.isBuiltinTypeName(name)) {
        return false;
    }
    if (choice == nullptr) {
        return true;
    }
    if (name == "Result" || name == "Maybe") {
        return false;
    }
    return !(name == "ArenaError" && isBuiltinChoiceTemplateDecl(*choice));
}

std::string reservedBuiltinTypeMessage(const std::string& name, const std::string& kind) {
    return "'" + name + "' is a built-in type name and cannot be redeclared as a " + kind +
        ". Rename it, for example 'My" + name + "', so `" + name +
        "` keeps meaning the built-in type.";
}

} // namespace

void SemanticAnalyzer::declareTopLevel(const ModuleDecl* module) {
    for (const auto& decl : module->declarations) {
        if (auto* shape = dynamic_cast<ShapeDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, shape->name, nullptr)) {
                continue;
            }
            if (shape->isViewShape) {
                typeCatalog.registerViewShapeName(shape->name, shape->scopeParamName);
            } else {
                typeCatalog.registerShapeName(shape->name, shape->typeParams.size());
            }
            typeCatalog.registerNominalIdentity(shape->name, nominalTypeIdentity(module->name, shape->name));
        } else if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, choice->name, choice)) {
                continue;
            }
            typeCatalog.registerChoiceName(choice->name, choice->typeParams.size());
            if (!isBuiltinChoiceTemplateDecl(*choice)) {
                typeCatalog.registerNominalIdentity(
                    choice->name, nominalTypeIdentity(module->name, choice->name));
            }
        }
    }

    for (const auto& decl : module->declarations) {
        auto sym = std::make_shared<Symbol>();

        if (auto* fn = dynamic_cast<FnDecl*>(decl.get())) {
            sym->name = fn->name;
            sym->kind = SymbolKind::Function;
            sym->type = makeUnknownType(fn->name);
            if (!scopes.define(fn->name, sym)) {
                reportError(fn, "Duplicate declaration: " + fn->name);
            }
        } else if (auto* shape = dynamic_cast<ShapeDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, shape->name, nullptr)) {
                reportError(shape, reservedBuiltinTypeMessage(shape->name, "shape"));
                continue;
            }
            sym->name = shape->name;
            sym->kind = SymbolKind::Shape;
            sym->type = makeOwnedType(shape->name);
            if (!scopes.define(shape->name, sym)) {
                reportError(shape, "Duplicate type declaration: " + shape->name);
            }
        } else if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, choice->name, choice)) {
                reportError(choice, reservedBuiltinTypeMessage(choice->name, "choice"));
                continue;
            }
            sym->name = choice->name;
            sym->kind = SymbolKind::Choice;
            sym->type = makeOwnedType(choice->name);
            if (!scopes.define(choice->name, sym)) {
                reportError(choice, "Duplicate type declaration: " + choice->name);
            }
        } else if (auto* stat = dynamic_cast<StaticDecl*>(decl.get())) {
            sym->name = stat->name;
            sym->kind = SymbolKind::Variable;
            sym->isStatic = true;
            sym->type = makeUnknownType(stat->name);
            if (!scopes.define(stat->name, sym)) {
                reportError(stat, "Duplicate static declaration: " + stat->name);
            }
        } else if (auto* contract = dynamic_cast<ContractDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, contract->name, nullptr)) {
                reportError(contract, reservedBuiltinTypeMessage(contract->name, "contract"));
                continue;
            }
            sym->name = contract->name;
            sym->kind = SymbolKind::Contract;
            sym->type = makePlainType(contract->name);
            if (!scopes.define(contract->name, sym)) {
                reportError(contract, "Duplicate contract declaration: " + contract->name);
            }
        }
    }
}

void SemanticAnalyzer::resolveTopLevelTypes(const ModuleDecl* module) {
    for (const auto& decl : module->declarations) {
        if (auto* shape = dynamic_cast<ShapeDecl*>(decl.get())) {
            if (!isReservedBuiltinTypeDecl(typeCatalog, shape->name, nullptr)) {
                analyzeShapeDecl(shape);
            }
        } else if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (!isReservedBuiltinTypeDecl(typeCatalog, choice->name, choice)) {
                analyzeChoiceDecl(choice);
            }
        } else if (auto* stat = dynamic_cast<StaticDecl*>(decl.get())) {
            auto sym = lookupSymbol(stat->name);
            if (sym) {
                sym->type = resolveTypeNode(stat->type.get(), {});
                if (sym->type.name == "Array") {
                    reportError(stat, "Global fixed Array values are out of scope; Array is supported only as a local or function value.");
                } else {
                    // Static whitelist (maturity K15): exactly the scalar
                    // types both native backends materialize. Anything
                    // else (String, shape, collection, Float128, Unit)
                    // is rejected here with a span instead of passing
                    // check and failing, or silently becoming 0 in the
                    // text backend.
                    static const std::unordered_set<std::string> supportedStaticTypes = {
                        "Bool", "Char", "Str",
                        "Int8", "Int16", "Int32", "Int64", "Int128",
                        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
                        "Float32", "Float64"};
                    if (!sym->type.isUnknown() && sym->type.viewKind.empty() &&
                        !supportedStaticTypes.contains(sym->type.name)) {
                        reportError(
                            stat,
                            "Static '" + stat->name + "' type '" + sym->type.describe() +
                                "' is not a supported static type (supported: Bool, Char, Str, "
                                "integer widths, USize, Float32 and Float64).");
                    }
                }
            }
            if (stat->init) {
                const ResolvedType initType = analyzeExpr(stat->init.get(), sym ? &sym->type : nullptr);
                if (sym && !canAssignType(initType, sym->type)) {
                    reportError(stat->init.get(), "Static initializer type mismatch: expected " + sym->type.describeWithOrigin() + ", got " + initType.describeWithOrigin());
                }
                bool isLiteral = dynamic_cast<IntExpr*>(stat->init.get()) != nullptr ||
                                 dynamic_cast<FloatExpr*>(stat->init.get()) != nullptr ||
                                 dynamic_cast<StringExpr*>(stat->init.get()) != nullptr ||
                                 dynamic_cast<CharExpr*>(stat->init.get()) != nullptr ||
                                 dynamic_cast<BoolExpr*>(stat->init.get()) != nullptr;
                if (!isLiteral) {
                    // A negated numeric literal is still a literal
                    // (maturity K9): `static x: Int32 = -1`.
                    if (const auto* unary = dynamic_cast<UnaryExpr*>(stat->init.get());
                        unary != nullptr && unary->op == "-" &&
                        (dynamic_cast<IntExpr*>(unary->operand.get()) != nullptr ||
                         dynamic_cast<FloatExpr*>(unary->operand.get()) != nullptr)) {
                        isLiteral = true;
                    }
                }
                if (!isLiteral) {
                    reportError(stat->init.get(), "Static variable initializer must be a compile-time literal expression.");
                }
            } else {
                reportError(stat, "Static variable requires an initializer.");
            }
        } else if (auto* contract = dynamic_cast<ContractDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, contract->name, nullptr)) {
                continue;
            }
            ContractInfo info;
            info.name = contract->name;
            info.typeParams = contract->typeParams;
            for (const auto& method : contract->methods) {
                FunctionSignature sig;
                std::unordered_set<std::string> typeParams;
                for (const auto& param : contract->typeParams) {
                    typeParams.insert(param);
                }
                for (const auto& param : method->params) {
                    if (param.isSelf) {
                        std::string vk = param.type ? param.type->viewKind : "";
                        ResolvedType selfType;
                        if (!vk.empty()) {
                            selfType = asViewType(makeOwnedType("Self"), vk);
                        } else {
                            selfType = makeOwnedType("Self");
                        }
                        sig.receiverType = selfType;
                    } else {
                        const ResolvedType paramType = resolveTypeNode(param.type.get(), typeParams);
                        if (paramType.name == "Unit") {
                            reportError(param.span, "Parameter '" + param.name + "' cannot have type Unit yet; Unit is supported only as a function return type.");
                        }
                        sig.paramTypes.push_back(paramType);
                    }
                }
                sig.returnType = method->returnType ? resolveTypeNode(method->returnType.get(), typeParams) : makePlainType("Unit");
                populateFunctionScopeMetadata(sig);
                if (info.methods.contains(method->name)) {
                    reportError(method.get(),
                                "Duplicate method '" + method->name + "' in contract '" +
                                    contract->name +
                                    "'. Hint: keep one declaration of '" + method->name +
                                    "'; contracts cannot overload a method name.");
                    continue;
                }
                info.methods[method->name] = sig;
                // Also register contract method signature for type-checking
                analysisResult.contractMethods[contract->name + "." + method->name] = sig;
            }
            analysisResult.contractsByName[contract->name] = info;
        }
    }

    for (const auto& decl : module->declarations) {
        if (auto* fn = dynamic_cast<FnDecl*>(decl.get())) {
            FunctionSignature signature;
            std::unordered_set<std::string> typeParams;

            for (const auto& param : fn->params) {
                const ResolvedType paramType = resolveTypeNode(param.type.get(), typeParams);
                if (paramType.name == "Unit") {
                    reportError(param.span, "Parameter '" + param.name + "' cannot have type Unit yet; Unit is supported only as a function return type.");
                }
                signature.paramTypes.push_back(paramType);
            }

            signature.returnType = fn->returnType
                ? resolveTypeNode(fn->returnType.get(), typeParams)
                : makePlainType("Unit");
            populateFunctionScopeMetadata(signature);
            signature.isDeprecated = fn->hasAnnotation("deprecated");
            signature.identity = currentModuleName + "::" + fn->name;

            if (fn->name == "main") {
                // The entry signature is validated here so `claw check`
                // does not green-light a program `claw build` must reject.
                const bool validReturn = signature.returnType.viewKind.empty() &&
                    (signature.returnType.name == "Unit" ||
                     signature.returnType.name == "Int32");
                if (!signature.paramTypes.empty() || !validReturn) {
                    std::string params;
                    for (size_t i = 0; i < signature.paramTypes.size(); ++i) {
                        if (i != 0) {
                            params += ", ";
                        }
                        params += signature.paramTypes[i].describe();
                    }
                    reportError(
                        fn,
                        "`main` must take no parameters and return Unit or Int32. Got `main(" +
                            params + ") -> " + signature.returnType.describe() +
                            "`. Hint: move inputs into a helper function called from `main`, "
                            "and return an exit code as Int32 or nothing (Unit).");
                }
            }

            analysisResult.functionSignatures[fn] = signature;
            analysisResult.functionsByName[fn->name] = signature;
        } else if (auto* impl = dynamic_cast<ImplementsDecl*>(decl.get())) {
            // The target must be a declared shape/choice. Implementing an
            // unknown name used to pass `check` and fail in both backends,
            // and implementing a built-in type (e.g. String.clone) was
            // silently shadowed by the built-in method.
            if (typeCatalog.isBuiltinTypeName(impl->typeName)) {
                reportError(impl,
                            "Cannot implement methods for built-in type '" + impl->typeName +
                                "'; its methods are provided by the language and cannot be "
                                "replaced. Hint: wrap it in your own shape and implement "
                                "methods on that shape instead.");
            } else if (!lookupShape(impl->typeName) && !lookupChoice(impl->typeName)) {
                reportError(impl,
                            "Unknown type '" + impl->typeName +
                                "' in implements declaration. Hint: declare `shape " +
                                impl->typeName + " { ... }` (or import it) before "
                                "implementing methods for it.");
            }
            std::unordered_map<std::string, FunctionSignature> implMethodSignatures;
            for (const auto& method : impl->methods) {
                FunctionSignature signature;
                std::unordered_set<std::string> typeParams;

                for (const auto& param : method->params) {
                    if (param.isSelf) {
                        std::string vk = param.type ? param.type->viewKind : "";
                        ResolvedType selfType;
                        if (!vk.empty()) {
                            selfType = asViewType(makeOwnedType(impl->typeName), vk);
                        } else {
                            selfType = makeOwnedType(impl->typeName);
                        }
                        selfType.nominalIdentity =
                            typeCatalog.nominalIdentityFor(impl->typeName);
                        signature.receiverType = selfType;
                    } else {
                        const ResolvedType paramType = resolveTypeNode(param.type.get(), typeParams);
                        if (paramType.name == "Unit") {
                            reportError(param.span, "Parameter '" + param.name + "' cannot have type Unit yet; Unit is supported only as a function return type.");
                        }
                        signature.paramTypes.push_back(paramType);
                    }
                }

                signature.returnType = method->returnType
                    ? resolveTypeNode(method->returnType.get(), typeParams)
                    : makePlainType("Unit");
                populateFunctionScopeMetadata(signature);

                std::string fullMethodName = impl->typeName + "." + method->name;
                signature.isDeprecated = method->hasAnnotation("deprecated");
                signature.identity = currentModuleName + "::" + fullMethodName;
                if (analysisResult.functionsByName.contains(fullMethodName)) {
                    // No overloading: a second definition used to overwrite
                    // the first here, pass `check`, then fail in both
                    // backends as an ambiguous duplicate function.
                    reportError(method.get(),
                                "Duplicate method '" + fullMethodName +
                                    "'. Hint: keep one definition of '" + method->name +
                                    "' for '" + impl->typeName +
                                    "'; methods cannot be overloaded or redefined.");
                    continue;
                }
                analysisResult.functionSignatures[method.get()] = signature;
                analysisResult.functionsByName[fullMethodName] = signature;
                implMethodSignatures[method->name] = signature;
            }

            if (impl->contractName.has_value()) {
                validateContractImplementation(*impl, implMethodSignatures);
                analysisResult.shapeContracts[impl->typeName].push_back(*impl->contractName);
            }
        }
    }
}

void SemanticAnalyzer::validateContractImplementation(
    const ImplementsDecl& impl,
    const std::unordered_map<std::string, FunctionSignature>& implMethods) {
    const std::string& contractName = *impl.contractName;

    const auto contractIt = analysisResult.contractsByName.find(contractName);
    if (contractIt == analysisResult.contractsByName.end()) {
        reportError(&impl, "Unknown contract: " + contractName);
        return;
    }

    // Reject implementing the same contract twice for the same shape.
    const auto& existing = analysisResult.shapeContracts[impl.typeName];
    if (std::find(existing.begin(), existing.end(), contractName) != existing.end()) {
        reportError(&impl, "Contract '" + contractName + "' is already implemented for '" + impl.typeName + "'.");
        return;
    }

    const ContractInfo& contract = contractIt->second;
    for (const auto& [methodName, contractSig] : contract.methods) {
        const auto implIt = implMethods.find(methodName);
        if (implIt == implMethods.end()) {
            reportError(&impl, "Contract '" + contractName + "' is not fully implemented: missing method '" + methodName + "'.");
            continue;
        }

        const FunctionSignature& implSig = implIt->second;

        // `Self` in the contract resolves to the implementing type.
        const auto substituteSelf = [&](const ResolvedType& t) {
            ResolvedType out = t;
            if (out.name == "Self") {
                out.name = impl.typeName;
            }
            return out;
        };

        if (contractSig.receiverType.has_value() != implSig.receiverType.has_value()) {
            reportError(&impl, "Method '" + methodName + "' receiver type does not match contract '" + contractName + "'.");
        } else if (contractSig.receiverType.has_value()) {
            const ResolvedType expectedReceiver = substituteSelf(contractSig.receiverType.value());
            if (expectedReceiver.isView() != implSig.receiverType->isView() || 
                expectedReceiver.viewKind != implSig.receiverType->viewKind) {
                reportError(&impl, "Method '" + methodName + "' receiver type does not match contract '" + contractName + "': expected " + expectedReceiver.describe() + ", got " + implSig.receiverType->describe() + ".");
            }
        }

        if (contractSig.paramTypes.size() != implSig.paramTypes.size()) {
            reportError(&impl, "Method '" + methodName + "' does not match contract '" + contractName +
                                 "': expected " + std::to_string(contractSig.paramTypes.size()) +
                                 (contractSig.paramTypes.size() == 1 ? " parameter, got " : " parameters, got ") +
                                 std::to_string(implSig.paramTypes.size()) + ".");
            continue;
        }

        for (size_t i = 0; i < contractSig.paramTypes.size(); ++i) {
            const ResolvedType expected = substituteSelf(contractSig.paramTypes[i]);
            const ResolvedType actual = implSig.paramTypes[i];
            if (expected.describe() != actual.describe()) {
                reportError(&impl, "Method '" + methodName + "' parameter " + std::to_string(i) +
                                     " does not match contract '" + contractName + "': expected " +
                                     expected.describe() + ", got " + actual.describe() + ".");
            }
        }

        const ResolvedType expectedReturn = substituteSelf(contractSig.returnType);
        if (expectedReturn.describe() != implSig.returnType.describe()) {
            reportError(&impl, "Method '" + methodName + "' return type does not match contract '" +
                                 contractName + "': expected " + expectedReturn.describe() +
                                 ", got " + implSig.returnType.describe() + ".");
        }
    }
}

void SemanticAnalyzer::validateNamedLayouts(const ModuleDecl* module) {
    for (const auto& decl : module->declarations) {
        if (auto* shape = dynamic_cast<ShapeDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, shape->name, nullptr)) {
                continue;
            }
            bool hadSpecificError = false;
            std::vector<std::string> stack{shape->name};
            const auto* info = lookupShape(shape->name);
            if (info) {
                for (const auto& field : shape->fields) {
                    // Re-validate arena payloads now that every shape
                    // is registered (a field may name a shape declared
                    // later); identical diagnostics are deduplicated.
                    const auto fieldTypeIt = info->fields.find(field.name);
                    if (fieldTypeIt != info->fields.end()) {
                        validateArenaTypesInType(fieldTypeIt->second, shape);
                    }
                    const auto fieldIt = info->fields.find(field.name);
                    if (fieldIt == info->fields.end()) {
                        continue;
                    }
                    if (containsOwnedTupleValue(fieldIt->second)) {
                        reportError(
                            field.span,
                            "Shape fields cannot contain tuples with owned fields yet; cleanup of owned tuple fields inside a shape is not implemented.");
                        hadSpecificError = true;
                    }
                    hadSpecificError = validateOwnedLayoutDependency(shape->name, fieldIt->second, field.span, stack) || hadSpecificError;
                }
            }

            ResolvedType type = makeOwnedType(shape->name);
            const auto layout = computeTypeLayout(type, analysisResult, target);
            if (!layout.has_value() && !hadSpecificError) {
                reportError(shape, "Type layout could not be resolved for '" + shape->name + "'. Use indirection or remove recursive owned fields.");
            }
        } else if (auto* choice = dynamic_cast<ChoiceDecl*>(decl.get())) {
            if (isReservedBuiltinTypeDecl(typeCatalog, choice->name, choice)) {
                continue;
            }
            bool hadSpecificError = false;
            std::vector<std::string> stack{choice->name};
            const auto* info = lookupChoice(choice->name);
            if (info) {
                for (const auto& [variantName, variantInfo] : info->variants) {
                    for (const auto& payloadType : variantInfo.payloadTypes) {
                        validateArenaTypesInType(payloadType, choice);
                    }
                }
                for (const auto& variant : choice->variants) {
                    const auto variantIt = info->variants.find(variant.tag);
                    if (variantIt == info->variants.end()) {
                        continue;
                    }
                    for (size_t i = 0; i < variant.payloads.size() && i < variantIt->second.payloadTypes.size(); ++i) {
                        hadSpecificError = validateOwnedLayoutDependency(choice->name, variantIt->second.payloadTypes[i], variant.payloads[i].span, stack) || hadSpecificError;
                    }
                }
            }

            ResolvedType type = makeOwnedType(choice->name);
            const auto layout = computeTypeLayout(type, analysisResult, target);
            if (!layout.has_value() && !hadSpecificError) {
                reportError(choice, "Type layout could not be resolved for '" + choice->name + "'. Use indirection or remove recursive owned payloads.");
            }
        }
    }
}

bool SemanticAnalyzer::validateOwnedLayoutDependency(
    const std::string& rootName,
    const ResolvedType& type,
    const SourceSpan& span,
    std::vector<std::string>& stack) {
    if (type.isUnknown() || type.isOpaqueExternal() || type.isPlain() || type.isView() || type.isGeneric) {
        return false;
    }
    if (type.name == "Str" || type.name == "Span" || type.name == "CStr" ||
        type.name == "OwnedCStr" || type.name == "Vec" || type.name == "Map" || type.name == "Set" ||
        type.name == "Queue" || type.name == "Arena" || type.name == "Id" ||
        type.name == "ArenaError" || type.name == "Anchor" ||
        type.name == "Addr" || type.name == "RawPtr" || type.name == "RawMut" ||
        type.name == "Fn") {
        return false;
    }

    const std::string stackKey =
        type.nominalIdentity.empty() ? type.name : type.nominalIdentity;
    const auto stackIt = std::find(stack.begin(), stack.end(), stackKey);
    if (stackIt != stack.end()) {
        std::string cycle;
        for (auto it = stackIt; it != stack.end(); ++it) {
            if (!cycle.empty()) {
                cycle += " -> ";
            }
            cycle += *it;
        }
        cycle += " -> " + stackKey;
        reportError(span, "Owned type layout cycle requires indirection: " + cycle + ".");
        return true;
    }

    if (type.name == "Pool" && type.params.size() == 2) {
        // Inline slots: the payload is part of this value's layout,
        // so a cycle through Pool[T, N] has no finite size. (Heap
        // Arena[T] above is an indirection and stays exempt.)
        return validateOwnedLayoutDependency(
            rootName, type.params.front(), span, stack);
    }

    const auto* shape = lookupShapeForType(type);
    const auto* choice = lookupChoiceForType(type);
    if (!shape && !choice) {
        return false;
    }

    stack.push_back(stackKey);
    bool hadError = false;

    if (shape) {
        for (const auto& fieldName : shape->fieldOrder) {
            const auto fieldIt = shape->fields.find(fieldName);
            if (fieldIt == shape->fields.end()) {
                continue;
            }
            const ResolvedType fieldType = instantiateGenericType(
                fieldIt->second,
                shape->typeParams,
                type.params,
                "shape '" + type.name + "'");
            hadError = validateOwnedLayoutDependency(rootName, fieldType, span, stack) || hadError;
        }
    }

    if (choice) {
        for (const auto& variantName : choice->variantOrder) {
            const auto variantIt = choice->variants.find(variantName);
            if (variantIt == choice->variants.end()) {
                continue;
            }
            for (const auto& payloadType : variantIt->second.payloadTypes) {
                const ResolvedType instantiatedPayload = instantiateGenericType(
                    payloadType,
                    choice->typeParams,
                    type.params,
                    "choice '" + type.name + "'");
                hadError = validateOwnedLayoutDependency(rootName, instantiatedPayload, span, stack) || hadError;
            }
        }
    }

    stack.pop_back();
    return hadError;
}

} // namespace claw::frontend
