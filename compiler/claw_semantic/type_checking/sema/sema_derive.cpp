#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

// `@derive(Show, Default, Hash, Equal)` registration and field
// validation (PRD section 22 point 3; Hash/Equal are the Set/Map
// key contracts of 2026-12-24, derivable on a shape only -- a
// choice derives neither and implements them by hand). A derive
// is an ordinary contract
// implementation whose bounds are conditional on the type
// parameters that actually appear in fields/payloads; overlap with
// a hand-written implementation is rejected by the shared
// registerContractImpl path in sema_contracts.cpp.

namespace claw::frontend {

using namespace sema_detail;

namespace {

ResolvedType genericParamType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Owned;
    type.isGeneric = true;
    return type;
}

void collectGenericParams(const ResolvedType& type,
                          std::unordered_set<std::string>& out) {
    if (type.isGeneric) {
        out.insert(type.name);
    }
    for (const auto& param : type.params) {
        collectGenericParams(param, out);
    }
}

// Match an implementation target pattern against a concrete type,
} // namespace

void SemanticAnalyzer::registerDerives(const ModuleDecl* module) {
    for (const auto& decl : module->declarations) {
        const ShapeDecl* shape = dynamic_cast<const ShapeDecl*>(decl.get());
        const ChoiceDecl* choice = dynamic_cast<const ChoiceDecl*>(decl.get());
        if (!shape && !choice) {
            continue;
        }
        const std::string typeName = shape ? shape->name : choice->name;
        const std::vector<std::string>& typeParams =
            shape ? shape->typeParams : choice->typeParams;
        for (const auto& annotation : decl->annotations) {
            if (annotation.name != "derive") {
                continue;
            }
            if (shape && shape->isViewShape) {
                reportError(
                    annotation.span,
                    "`@derive` is not supported on a view shape yet: '" +
                        typeName +
                        "' borrows its fields. Hint: derive on the owned "
                        "shape that owns the data instead.", "CAT0109");
                continue;
            }
            for (const auto& contract : annotation.args) {
                if (contract == "Send" || contract == "Sync") {
                    reportError(
                        annotation.span,
                        "`@derive(" + contract +
                            ")` is not allowed: '" + contract +
                            "' is derived automatically from the contents "
                            "of '" + typeName +
                            "' and is never written by hand. Hint: remove "
                            "it from `@derive(...)`; a bound `T: " +
                            contract + "` already sees the derived fact.", "CAT0109");
                    continue;
                }
                if (choice && contract == "Default") {
                    // ratified design decision, 2026-12-23: `@derive(Default)` on a
                    // choice is rejected by name in the frontend,
                    // whether or not `default()` is ever called:
                    // the compiler chooses no variant for the
                    // programmer, not even the first. No derived
                    // implementation is registered, so a later
                    // `Type.default()` or bound check sees no
                    // Default fact either.
                    reportError(
                        annotation.span,
                        "`@derive(Default)` on choice '" + typeName +
                            "' is rejected by design: a choice "
                            "chooses no variant for you, not even the "
                            "first. Hint: construct the variant you "
                            "mean, or write `implements " + typeName +
                            " with Default { fn default() -> " +
                            typeName +
                            " { ... } }` by hand and return that "
                            "variant from `default()`.", "CAT0109");
                    continue;
                }
                if (choice && (contract == "Hash" || contract == "Equal")) {
                    // ratified design decision, 2026-12-24: `@derive(Hash)` /
                    // `@derive(Equal)` on a choice is rejected by
                    // name; which payloads identify a case is the
                    // programmer's decision, written by hand. No
                    // derived implementation is registered, so a
                    // later key check sees no Hash/Equal fact.
                    reportError(
                        annotation.span,
                        "`@derive(" + contract + ")` on choice '" +
                            typeName +
                            "' is rejected by design: a choice "
                            "derives neither `Hash` nor `Equal`, "
                            "because which payloads identify a case "
                            "is your decision. Hint: write "
                            "`implements " + typeName + " with " +
                            contract + " { fn " +
                            (contract == "Hash"
                                 ? "hash(self: ref) -> UInt64"
                                 : "equal(self: ref, other: ref " +
                                       typeName + ") -> Bool") +
                            " { ... } }` by hand, or wrap the choice "
                            "in a shape and derive there.",
                        "CAT0109");
                    continue;
                }
                if (contract != "Show" && contract != "Default" &&
                    contract != "Hash" && contract != "Equal") {
                    reportError(
                        annotation.span,
                        "Contract '" + contract +
                            "' cannot be derived: only the builtin "
                            "contracts `Show`, `Default`, `Hash` and "
                            "`Equal` have a field-by-field "
                            "derivation. Hint: write "
                            "`implements " + typeName + " with " + contract +
                            " { ... }` by hand, or derive one of "
                            "`Show`/`Default`/`Hash`/`Equal`.", "CAT0109");
                    continue;
                }
                ContractImplInfo impl;
                impl.targetName = typeName;
                impl.targetIdentity =
                    nominalTypeIdentity(currentModuleName, typeName);
                impl.typeParams = typeParams;
                for (const auto& param : typeParams) {
                    impl.targetArgs.push_back(genericParamType(param));
                }
                impl.contractName = contract;
                impl.contractIdentity = "builtin::" + contract;
                impl.identity = currentModuleName + "::derive::" +
                    impl.targetIdentity + " with " + impl.contractIdentity;
                impl.isDerived = true;
                impl.span = annotation.span;
                // A generic field makes the derived implementation
                // conditional: `Box[T]` shows exactly when `T` does.
                std::unordered_set<std::string> usedParams;
                if (shape) {
                    if (const ShapeInfo* info = lookupShape(typeName)) {
                        for (const auto& fieldName : info->fieldOrder) {
                            const auto fieldIt = info->fields.find(fieldName);
                            if (fieldIt != info->fields.end()) {
                                collectGenericParams(fieldIt->second, usedParams);
                            }
                        }
                    }
                } else if (const ChoiceInfo* info = lookupChoice(typeName)) {
                    for (const auto& variantName : info->variantOrder) {
                        const auto variantIt = info->variants.find(variantName);
                        if (variantIt == info->variants.end()) {
                            continue;
                        }
                        for (const auto& payload : variantIt->second.payloadTypes) {
                            collectGenericParams(payload, usedParams);
                        }
                    }
                }
                for (const auto& param : typeParams) {
                    if (usedParams.contains(param)) {
                        impl.bounds.push_back(BoundInfo{param, contract, "builtin::" + contract, {}});
                    }
                }
                registerContractImpl(std::move(impl), decl.get());
                if (shape) {
                    auto& info = analysisResult.shapesByName[typeName];
                    info.derivedContracts.push_back(contract);
                    analysisResult.shapesByIdentity[
                        nominalTypeIdentity(currentModuleName, typeName)] = info;
                } else {
                    auto& info = analysisResult.choicesByName[typeName];
                    info.derivedContracts.push_back(contract);
                    analysisResult.choicesByIdentity[
                        nominalTypeIdentity(currentModuleName, typeName)] = info;
                }
            }
        }
    }
}

void SemanticAnalyzer::validateDeriveFields(const ModuleDecl* module) {
    // Runs after every implementation is registered, so a field
    // whose contract comes from a manual `implements` later in the
    // module still counts. The derived implementation is only as
    // good as its weakest field.
    for (const auto& decl : module->declarations) {
        const ShapeDecl* shape = dynamic_cast<const ShapeDecl*>(decl.get());
        const ChoiceDecl* choice = dynamic_cast<const ChoiceDecl*>(decl.get());
        if (!shape && !choice) {
            continue;
        }
        const std::string typeName = shape ? shape->name : choice->name;
        for (const auto& annotation : decl->annotations) {
            if (annotation.name != "derive") {
                continue;
            }
            for (const auto& contract : annotation.args) {
                if (contract != "Show" && contract != "Default" &&
                    contract != "Hash" && contract != "Equal") {
                    continue;
                }
                if (choice && (contract == "Default" ||
                               contract == "Hash" ||
                               contract == "Equal")) {
                    // Already rejected by name in registerDerives
                    // (Default, Hash and Equal on a choice);
                    // checking payloads would only cascade.
                    continue;
                }
                std::vector<BoundInfo> activeBounds;
                for (const auto& param :
                     (shape ? shape->typeParams : choice->typeParams)) {
                    activeBounds.push_back(BoundInfo{param, contract, "builtin::" + contract, {}});
                }
                const auto checkField = [&](const std::string& fieldName,
                                            const ResolvedType& fieldType,
                                            const SourceSpan& span) {
                    if (satisfiesContract(fieldType, contract, {},
                                          activeBounds)) {
                        return;
                    }
                    const bool choiceDefault =
                        contract == "Default" &&
                        lookupChoice(fieldType.name) != nullptr;
                    const std::string builtin_hint =
                        (contract == "Hash" || contract == "Equal")
                            ? hashEqualTutorHint(fieldType, contract)
                            : noShowDefaultHint(fieldType, contract);
                    reportError(
                        span,
                        "Cannot derive '" + contract + "' for '" + typeName +
                            "': field '" + fieldName + "' has type '" +
                            fieldType.describeDiagnostic() +
                            "', which does not implement '" + contract +
                            "'." +
                            (choiceDefault
                                 ? " Hint: write `implements " +
                                       fieldType.name +
                                       " with Default { ... }` by hand "
                                       "(`@derive(Default)` on a choice "
                                       "is rejected by design), "
                                       "change the field type, or write "
                                       "`implements " + typeName +
                                       " with " + contract +
                                       " { ... }` by hand."
                                 : !builtin_hint.empty()
                                       ? builtin_hint +
                                             " Or change the field type, or "
                                             "write `implements " +
                                             typeName + " with " + contract +
                                             " { ... }` by hand."
                                       : " Hint: implement or `@derive(" +
                                             contract + ")` for '" +
                                             fieldType.name +
                                             "', change the field type, or "
                                             "write `implements " +
                                             typeName + " with " + contract +
                                             " { ... }` by hand."), "CAT0109");
                };
                if (shape) {
                    const ShapeInfo* info = lookupShape(typeName);
                    if (!info) {
                        continue;
                    }
                    for (const auto& field : shape->fields) {
                        const auto fieldIt = info->fields.find(field.name);
                        if (fieldIt != info->fields.end()) {
                            checkField(field.name, fieldIt->second, field.span);
                        }
                    }
                } else {
                    const ChoiceInfo* info = lookupChoice(typeName);
                    if (!info) {
                        continue;
                    }
                    for (const auto& variant : choice->variants) {
                        const auto variantIt = info->variants.find(variant.tag);
                        if (variantIt == info->variants.end()) {
                            continue;
                        }
                        for (size_t i = 0;
                             i < variantIt->second.payloadTypes.size(); ++i) {
                            checkField(
                                variant.tag + " payload " +
                                    std::to_string(i),
                                variantIt->second.payloadTypes[i],
                                variant.span);
                        }
                    }
                }
            }
        }
    }
}

} // namespace claw::frontend
