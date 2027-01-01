#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>
#include <unordered_set>

namespace claw::frontend {

using namespace sema_detail;

void SemanticAnalyzer::analyzeDecl(Decl* decl) {
    if (auto* fn = dynamic_cast<FnDecl*>(decl)) {
        analyzeFnDecl(fn);
    } else if (auto* impl = dynamic_cast<ImplementsDecl*>(decl)) {
        for (const auto& method : impl->methods) {
            // A generated `@constructor` body constructs its own
            // shape: not a user use of a dated API.
            if (method->isGeneratedConstructor) {
                ++compatSuppressionDepth;
            }
            analyzeFnDecl(method.get(), impl->typeName);
            if (method->isGeneratedConstructor) {
                --compatSuppressionDepth;
            }
        }
    }
}

void SemanticAnalyzer::analyzeFnDecl(FnDecl* fn, const std::string& receiverTypeName) {
    if (fn->isForeignC) {
        // A `foreign c` entry is only a signature; its contract was
        // registered and validated in resolveTopLevelTypes.
        return;
    }
    if (!fn->body) {
        // Body-less declarations exist only as contract methods
        // (never analyzed here) and `foreign c` signatures (above).
        // A regular function or implements method without a body
        // would otherwise lower to an empty function that drops
        // nothing and returns nothing.
        reportError(fn->span,
                    "Function '" + fn->name +
                        "' has no body. Hint: add a `{ ... }` body, "
                        "or declare the signature in a `contract` or "
                        "a `foreign c { ... }` block if it is not "
                        "implemented in Cat.", "CAT0111");
        return;
    }
    enterSemanticScope();

    const FnDecl* previousFunction = currentFunction;
    const FunctionSignature* previousSignature = currentSignature;
    const ExprStmt* previousImplicitTailExpr = implicitTailExpr;
    const ViewSourceExpr previousViewReturnSources =
        currentViewReturnSources;
    const bool previousViewReturnSeen = currentViewReturnSeen;
    const AstNode* previousViewReturnNode = currentViewReturnNode;
    const auto previousStoreEffects = currentStoreEffectEquations;
    const auto previousLocalStoreSources = currentLocalStoreSources;
    const auto previousLocalStoreSourceKeys =
        currentLocalStoreSourceKeys;
    const auto previousLocalStoreForwards =
        currentLocalStoreForwards;
    const auto previousLocalStorePlacePaths =
        currentLocalStorePlacePaths;
    const auto previousReturnedLocalKeys =
        currentReturnedLocalKeys;
    const int previousRawDepth = rawDepth;
    const size_t previousNamedScopeCount = namedBorrowScopes.size();
    const size_t previousActiveNamedScopeCount = activeNamedScopes.size();
    currentFunction = fn;
    
    if (!receiverTypeName.empty()) {
        std::string fullMethodName = receiverTypeName + "." + fn->name;
        currentSignature = lookupFunctionSignature(fullMethodName);
    } else {
        currentSignature = lookupFunctionSignature(fn);
    }
    
    implicitTailExpr = nullptr;
    currentViewReturnSources = ViewSourceExpr{};
    currentViewReturnSeen = false;
    currentViewReturnNode = nullptr;
    currentStoreEffectEquations.clear();
    currentLocalStoreSources.clear();
    currentLocalStoreSourceKeys.clear();
    currentLocalStoreForwards.clear();
    currentLocalStorePlacePaths.clear();
    currentReturnedLocalKeys.clear();
    rawDepth = 0;
    // Generic definition checking (PRD section 22 point 1): the
    // body is checked once against the declared bounds, so method
    // calls and operators on a type parameter resolve through
    // `currentBounds` here, never through a call site's concrete
    // type.
    const std::vector<std::string> previousTypeParams = currentTypeParams;
    const std::vector<BoundInfo> previousBounds = currentBounds;
    currentTypeParams = currentSignature ? currentSignature->typeParams
                                         : std::vector<std::string>{};
    currentBounds = currentSignature ? currentSignature->bounds
                                     : std::vector<BoundInfo>{};

    if (currentSignature) {
        if (currentSignature->returnType.viewKind == "ref mut" ||
            (isBorrowedArenaResultType(currentSignature->returnType) &&
             currentSignature->returnType.params.front().viewKind == "ref mut")) {
            // The one exception never reaches here: a
            // contract method spelled `-> ref mut Span[T]`
            // and its matching implementation normalize
            // to the plain Span in signature registration
            // (2026-12-27, option A). Every other
            // `ref mut` return -- a free function, an
            // inherent method, an implementation whose
            // contract does not spell the form -- keeps
            // this rejection, tutored to the contract
            // spelling when a Span is what was meant.
            std::string message =
                "Safe functions cannot return ref mut views. "
                "Return an owned value or a ref view derived "
                "from a parameter.";
            if (isRefMutSpanType(currentSignature->returnType)) {
                message +=
                    " Hint: `-> ref mut Span[T]` is a "
                    "contract-only spelling: declare it on "
                    "the contract method and spell it back "
                    "exactly in the implementation, which "
                    "must derive the Span on every return "
                    "path from a unique `ref mut` source; "
                    "outside a contract, return the plain "
                    "`Span[T]` (writable only when the body "
                    "proof carries it) or store through a "
                    "`ref mut Span[T]` parameter.";
            }
            reportError(fn, message, "CAT0114");
        }
        std::vector<std::string> returnScopes;
        collectNamedScopeNames(currentSignature->returnType, returnScopes);
        std::vector<std::string> parameterScopes;
        for (const auto& paramType : currentSignature->paramTypes) {
            collectNamedScopeNames(paramType, parameterScopes);
        }
        for (const auto& scopeName : returnScopes) {
            if (std::find(parameterScopes.begin(), parameterScopes.end(), scopeName) == parameterScopes.end()) {
                reportError(
                    fn,
                    "Function '" + fn->name + "' return type uses scope name '" + scopeName +
                        "', but no parameter uses that scope name. Hint: add the same scope name to a ref parameter, or return an owned value.", "CAT0114");
            }
        }
        for (size_t i = 0; i < fn->params.size() && i < currentSignature->paramTypes.size(); ++i) {
            if (isRawAddressType(currentSignature->paramTypes[i])) {
                reportError(fn->params[i].span, "Raw address types are not allowed in safe function parameters.", "CAT0115");
            }
        }
        if (isRawAddressType(currentSignature->returnType)) {
            reportError(fn, "Raw address types are not allowed in safe function return types.", "CAT0115");
        }
        for (const auto& scopeName : currentSignature->scopeParams) {
            if (enterNamedBorrowScope(scopeName, fn->span, true)) {
                activeNamedScopes.push_back(scopeName);
            }
        }
    }

    size_t nonSelfParamIdx = 0;
    for (size_t i = 0; i < fn->params.size(); ++i) {
        ResolvedType type;
        if (fn->params[i].isSelf) {
            if (currentSignature && currentSignature->receiverType.has_value()) {
                type = currentSignature->receiverType.value();
            } else if (!receiverTypeName.empty()) {
                std::string vk = fn->params[i].type ? fn->params[i].type->viewKind : "";
                if (!vk.empty()) {
                    type = asViewType(makeOwnedType(receiverTypeName), vk);
                } else {
                    type = makeOwnedType(receiverTypeName);
                }
            } else {
                type = makeUnknownType();
            }
        } else {
            type = (currentSignature && nonSelfParamIdx < currentSignature->paramTypes.size())
                ? currentSignature->paramTypes[nonSelfParamIdx++]
                : makeUnknownType();
        }
        // A borrow-typed parameter (view, Span, carrier, or
        // a closure whose captures a forwarded result may
        // borrow) is a return source naming itself; an owned
        // parameter is not, so returning a view of it stays
        // CAT0114 in this body.
        std::optional<ViewSourceExpr> paramSources;
        if (typeMayCarryFnProvenance(type) ||
            typeContainsScopeName(type)) {
            ViewSourceExpr source;
            source.params.insert(i);
            // The parameter itself is the root path; a field
            // projection appends to it, and call composition
            // concatenates argument and callee paths.
            source.paramPaths[i].insert(std::vector<std::string>{});
            paramSources = std::move(source);
        }
        defineVariable(
            fn->params[i].name,
            type,
            false,
            "Duplicate parameter name: " + fn->params[i].name,
            fn->params[i].span,
            std::move(paramSources),
            nullptr,
            nullptr,
            BindingOrigin::Parameter);
    }

    bool hasImplicitTailReturn = false;
    if (fn->body) {
        if (!fn->body->statements.empty()) {
            implicitTailExpr = dynamic_cast<ExprStmt*>(fn->body->statements.back().get());
        }
        analyzeBlock(fn->body.get(), false);

        if (!fn->body->statements.empty()) {
            if (auto* tailExprStmt = dynamic_cast<ExprStmt*>(fn->body->statements.back().get())) {
                const ResolvedType valueType = tailExprStmt->expr
                    ? (lookupExprType(tailExprStmt->expr.get()) ? *lookupExprType(tailExprStmt->expr.get()) : makeUnknownType())
                    : makePlainType("Unit");
                hasImplicitTailReturn = valueType.name != "Never";

                const bool temporaryBorrow =
                    valueType.name != "Never" &&
                    typeContainsBorrowedStorage(valueType) &&
                    tailExprStmt->expr &&
                    checkBorrowFromTemporary(
                        tailExprStmt->expr.get(),
                        tailExprStmt->expr.get(),
                        "This view refers to a temporary value that is about to be destroyed. Hint: keep the owner in a local variable, then derive the view from it.",
                        tailExprStmt);
                if (temporaryBorrow) {
                    if (currentSignature &&
                        typeMayCarryFnProvenance(
                            currentSignature->returnType)) {
                        recordViewReturnSources(
                            tailExprStmt->expr.get(), tailExprStmt);
                    }
                } else if (valueType.name != "Never" && valueType.isOpaqueExternal()) {
                    reportError(tailExprStmt->expr.get(), opaqueExternalValueUseMessage(valueType, "implicit return value"), "CAT0115");
                } else if (valueType.name != "Never" && typeContainsScopeName(valueType) &&
                           !typeContainsScopeName(currentSignature ? currentSignature->returnType : makeUnknownType())) {
                    std::vector<std::string> valueScopes;
                    collectNamedScopeNames(valueType, valueScopes);
                    const std::string scopeName = valueScopes.empty() ? std::string{} : valueScopes.front();
                    if (!valueType.viewScope.empty()) {
                        reportError(
                            tailExprStmt,
                            "Scoped ref `" + valueType.describeDiagnostic() + "` cannot leave `scope " + valueType.viewScope +
                                "`. Return an owned value instead or keep the view inside that scope.", "CAT0114");
                    } else if (!valueType.scopeName.empty()) {
                        reportError(
                            tailExprStmt,
                            "Implicit return cannot let value `" + valueType.describeDiagnostic() +
                                "` leave `scope " + valueType.scopeName + "`. Return an owned value, use Anchor[T], or keep the view inside that scope.", "CAT0114");
                    } else {
                        reportError(
                            tailExprStmt,
                            "Implicit return cannot let value `" + valueType.describeDiagnostic() +
                                "` leave that scope because it contains a view tied to `scope " + scopeName + "`.", "CAT0114");
                    }
                } else if (valueType.name != "Never" && currentSignature &&
                           typeMayCarryFnProvenance(currentSignature->returnType)) {
                    const bool returnTypeMatches = valueType.isUnknown() ||
                        (currentSignature->returnType.isView()
                             ? canBorrowAsView(valueType, currentSignature->returnType)
                             : canAssignType(valueType, currentSignature->returnType));
                    if (!returnTypeMatches) {
                        reportError(
                            tailExprStmt,
                            "Implicit return type mismatch in function '" + currentFunction->name + "': expected " +
                                currentSignature->returnType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin(), "CAT0101");
                    }
                    recordViewReturnSources(tailExprStmt->expr.get(),
                                            tailExprStmt);
                } else if (valueType.name != "Never" && currentSignature && currentFunction &&
                           !valueType.isUnknown() &&
                           !canAssignType(valueType, currentSignature->returnType) &&
                           !canCopyOutPlain(valueType, currentSignature->returnType)) {
                    reportError(
                        tailExprStmt,
                        "Implicit return type mismatch in function '" + currentFunction->name + "': expected " +
                            currentSignature->returnType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin(), "CAT0101");
                }

                if (valueType.name != "Never" && rawDepth == 0 && isRawAddressType(valueType)) {
                    reportError(tailExprStmt, "Raw address values may only appear inside raw blocks.", "CAT0115");
                }
            }
        }
    }

    const bool unitReturn = currentSignature &&
        currentSignature->returnType.viewKind.empty() &&
        currentSignature->returnType.name == "Unit";

    if (currentSignature) {
        if (auto signatureIt =
                analysisResult.functionSignatures.find(fn);
            signatureIt != analysisResult.functionSignatures.end() &&
            !signatureIt->second.identity.empty()) {
            StoreEffectRecord record;
            record.effects = currentStoreEffectEquations;
            record.localSources = currentLocalStoreSources;
            record.localSourceKeys = currentLocalStoreSourceKeys;
            record.localForwards = currentLocalStoreForwards;
            record.localPlacePaths =
                currentLocalStorePlacePaths;
            record.returnedLocalKeys = currentReturnedLocalKeys;
            storeEffectEquations[signatureIt->second.identity] =
                std::move(record);
        }
    }
    if (currentSignature &&
        typeMayCarryFnProvenance(currentSignature->returnType)) {
        auto signatureIt = analysisResult.functionSignatures.find(fn);
        if (signatureIt != analysisResult.functionSignatures.end()) {
            // Store the return equation for the module
            // fixpoint; until it runs, the signature keeps
            // the conservative every-borrow-input may-set it
            // was seeded with, so a caller analyzed earlier
            // (or this body itself, recursively) guards every
            // candidate. The fixpoint then narrows it to the
            // exact proven set.
            if (!signatureIt->second.identity.empty()) {
                ViewReturnEquation equation;
                equation.sources = currentViewReturnSources;
                equation.seen = currentViewReturnSeen;
                equation.node = currentViewReturnNode;
                equation.signatureKey = receiverTypeName.empty()
                    ? fn->name
                    : receiverTypeName + "." + fn->name;
                viewReturnEquations[signatureIt->second.identity] =
                    std::move(equation);
            }
            // A method must not clobber a same-named free function.
            analysisResult.functionsByName[
                receiverTypeName.empty() ? fn->name : receiverTypeName + "." + fn->name] =
                signatureIt->second;
        }
        if (!currentViewReturnSeen &&
            typeCarriesBorrow(currentSignature->returnType)) {
            reportError(fn, "Borrowed-returning functions must return a view derived from one of their borrowed parameters.", "CAT0114");
        }
    } else if (currentSignature && !unitReturn && !hasImplicitTailReturn && (!fn->body || !blockDefinitelyTerminates(fn->body.get()))) {
        reportError(
            fn,
            "Function '" + fn->name + "' must end with a value of type " +
                currentSignature->returnType.describeDiagnostic() + " or use explicit return.", "CAT0101");
    }

    while (namedBorrowScopes.size() > previousNamedScopeCount) {
        namedBorrowScopes.pop_back();
    }
    activeNamedScopes.resize(previousActiveNamedScopeCount);
    currentTypeParams = previousTypeParams;
    currentBounds = previousBounds;
    currentFunction = previousFunction;
    currentSignature = previousSignature;
    implicitTailExpr = previousImplicitTailExpr;
    currentViewReturnSources = previousViewReturnSources;
    currentViewReturnSeen = previousViewReturnSeen;
    currentViewReturnNode = previousViewReturnNode;
    currentStoreEffectEquations = previousStoreEffects;
    currentLocalStoreSources = previousLocalStoreSources;
    currentLocalStoreSourceKeys = previousLocalStoreSourceKeys;
    currentLocalStoreForwards = previousLocalStoreForwards;
    currentLocalStorePlacePaths =
        previousLocalStorePlacePaths;
    currentReturnedLocalKeys = previousReturnedLocalKeys;
    rawDepth = previousRawDepth;
    exitSemanticScope();
}

void SemanticAnalyzer::analyzeShapeDecl(ShapeDecl* shape) {
    ShapeInfo info;
    info.compat = shape->compatMetadata();
    // A field naming the shape itself is the declaration, not
    // a use of a dated API.
    const std::string previousSuppressed = compatSuppressedTypeName;
    compatSuppressedTypeName = shape->name;
    info.isViewShape = shape->isViewShape;
    info.scopeParamName = shape->scopeParamName;
    info.typeParams = shape->typeParams;

    std::unordered_set<std::string> localTypeParams(shape->typeParams.begin(), shape->typeParams.end());
    std::unordered_set<std::string> seenFields;

    for (const auto& field : shape->fields) {
        if (!seenFields.insert(field.name).second) {
            reportError(field.span, "Duplicate field in shape '" + shape->name + "': " + field.name, "CAT0105");
            continue;
        }

        ResolvedType type = resolveTypeNode(field.type.get(), localTypeParams);
        const bool shapeFieldUsesDeclaredScope =
            shape->isViewShape && !shape->scopeParamName.empty() && type.isView() &&
            type.viewScope == shape->scopeParamName;
        if (!shapeFieldUsesDeclaredScope && !validateScopedViewType(type, field.type.get(), "shape fields")) {
            info.fields[field.name] = type;
            info.fieldOrder.push_back(field.name);
            if (field.isShared) {
                info.sharedFields.insert(field.name);
            }
            continue;
        }
        if (shape->isViewShape) {
            if (shape->scopeParamName.empty()) {
                reportError(shape, "view shape '" + shape->name + "' requires a scope name like [s].", "CAT0111");
            } else if (typeContainsBorrowedStorage(type) && !typeUsesOnlyNamedScope(type, shape->scopeParamName)) {
                reportError(
                    field.span,
                    "view shape '" + shape->name + "' field '" + field.name +
                        "' must use the declared scope name '" + shape->scopeParamName +
                        "' for every borrowed field.", "CAT0114");
            }
        } else if (typeContainsBorrowedStorage(type)) {
            reportError(
                field.span,
                "shape '" + shape->name + "' cannot store borrowed field '" + field.name + "' of type " +
                    type.describeDiagnostic() + ". A normal shape can be kept after the borrowed data is gone. Hint: use `String` for owned text, or keep `Str` local and pass it directly.", "CAT0114");
        } else if (type.isView() && type.viewScope.empty()) {
            reportError(
                field.span,
                "Shape '" + shape->name + "' cannot store " + type.describeDiagnostic() +
                    " directly in field '" + field.name +
                    "'. Store an owned value, use Anchor[T] for stable storage, or keep the view inside a scope block.", "CAT0114");
        }
        info.fields[field.name] = type;
        info.fieldOrder.push_back(field.name);
        if (field.isShared) {
            info.sharedFields.insert(field.name);
        }
    }

    compatSuppressedTypeName = previousSuppressed;
    analysisResult.shapesByName[shape->name] = info;
    analysisResult.shapesByIdentity[nominalTypeIdentity(currentModuleName, shape->name)] = info;
    const std::string canonicalName = canonicalTypeName(shape->name);
    if (canonicalName != shape->name) {
        analysisResult.shapesByName[canonicalName] = info;
    }
}

void SemanticAnalyzer::analyzeChoiceDecl(ChoiceDecl* choice) {
    ChoiceInfo info;
    info.compat = choice->compatMetadata();
    const std::string previousSuppressed = compatSuppressedTypeName;
    compatSuppressedTypeName = choice->name;
    info.typeParams = choice->typeParams;

    std::unordered_set<std::string> localTypeParams(choice->typeParams.begin(), choice->typeParams.end());
    std::unordered_set<std::string> seenVariants;

    for (const auto& variant : choice->variants) {
        const bool reservedCapitalizedVariant =
            (choice->name == "Result" && (variant.tag == "Ok" || variant.tag == "Fail")) ||
            (choice->name == "Maybe" && (variant.tag == "Some" || variant.tag == "None")) ||
            (choice->name == "ArenaError" &&
             (variant.tag == "StaleId" || variant.tag == "ForeignId" ||
              variant.tag == "OutOfBounds")) ||
            (choice->name == "CStrError" &&
             (variant.tag == "InteriorNul" ||
              variant.tag == "NotTerminated"));
        if (!reservedCapitalizedVariant && !startsWithLowercase(variant.tag)) {
            std::string lowercaseSuggestion = variant.tag;
            lowercaseSuggestion.front() = static_cast<char>(
                std::tolower(static_cast<unsigned char>(lowercaseSuggestion.front())));
            reportError(
                variant.span,
                "Choice variant '" + variant.tag + "' must start with a lowercase letter; use '" +
                    lowercaseSuggestion + "'.", "CAT0111");
        }

        if (!seenVariants.insert(variant.tag).second) {
            reportError(variant.span, "Duplicate variant in choice '" + choice->name + "': " + variant.tag, "CAT0105");
            continue;
        }

        ChoiceVariantInfo variantInfo;
        for (const auto& payload : variant.payloads) {
            ResolvedType payloadType = resolveTypeNode(payload.type.get(), localTypeParams);
            // An owned-field tuple choice payload is
            // exact: the choice drop glue drops the
            // payload tuple whole, owned fields once
            // (integrasi53 residual).
            if (!validateScopedViewType(payloadType, payload.type.get(), "choice payloads")) {
                variantInfo.payloadTypes.push_back(std::move(payloadType));
                continue;
            }
            // A user choice is owned storage like a normal shape:
            // it can be kept, returned, and stored after the
            // borrowed data is gone, and borrow tracking does not
            // follow a borrow into a choice payload. Reject every
            // borrowed payload, not only a top-level view: Span[T]
            // (and the tracked Maybe[Span[T]] / Maybe[Str] /
            // Result[ref T, ArenaError] carriers) nested in a
            // payload would otherwise escape untracked, the same
            // rule analyzeShapeDecl applies to shape fields.
            if (typeContainsBorrowedStorage(payloadType)) {
                reportError(
                    payload.span,
                    "Choice '" + choice->name + "' cannot store `" + payloadType.describeDiagnostic() +
                        "` in variant '" + variant.tag +
                        "': a choice payload must be owned, because the choice can be kept after the borrowed data is gone. Store an owned value (the collection itself instead of a Span, String instead of Str), use Anchor[T] for stable storage, or keep the borrow local and pass it directly.", "CAT0114");
            }
            variantInfo.payloadTypes.push_back(std::move(payloadType));
        }

        info.variants[variant.tag] = std::move(variantInfo);
        info.variantOrder.push_back(variant.tag);
    }

    compatSuppressedTypeName = previousSuppressed;
    analysisResult.choicesByName[choice->name] = info;
    analysisResult.choicesByIdentity[nominalTypeIdentity(currentModuleName, choice->name)] = info;
    const std::string canonicalName = canonicalTypeName(choice->name);
    if (canonicalName != choice->name) {
        analysisResult.choicesByName[canonicalName] = info;
    }
}

} // namespace claw::frontend
