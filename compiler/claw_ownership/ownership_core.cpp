#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"


namespace claw::frontend {

using namespace ownership_detail;

const OwnershipResult& OwnershipChecker::result() const {
    return ownershipResult;
}

void OwnershipChecker::reportError(const std::string& msg) {
    diagnostics.push_back(Diagnostic{"ownership", msg, {}});
}

void OwnershipChecker::reportError(const SourceSpan& span, const std::string& msg) {
    diagnostics.push_back(Diagnostic{"ownership", msg, span});
}

void OwnershipChecker::reportError(const AstNode* node, const std::string& msg) {
    reportError(node ? node->span : SourceSpan{}, msg);
}

void OwnershipChecker::reportError(const SourceSpan& span, const std::string& msg,
    const std::string& primaryLabel, const std::vector<DiagnosticLabel>& secondaryLabels) {
    diagnostics.emplace_back("ownership", msg, span, std::string{}, DiagnosticSeverity::Error,
        primaryLabel, secondaryLabels);
}

std::optional<SourceSpan> OwnershipChecker::borrowOrigin(const BorrowToken& token) const {
    return token.originSpan.isValid() ? std::optional<SourceSpan>(token.originSpan) : std::nullopt;
}

void OwnershipChecker::check(ModuleDecl* module, const SemanticAnalyzer& semanticAnalyzer) {
    semantic = &semanticAnalyzer;
    diagnostics.clear();
    varStates.clear();
    pathReachable = true;
    scopeStack.clear();
    borrowProvenance.clear();
    loopEdgeStack.clear();
    nextBindingIdentity = 0;
    nextBorrowId = 1;
    ownershipResult = OwnershipResult{};

    for (auto& decl : module->declarations) {
        checkDecl(decl.get());
    }

    if (!diagnostics.empty()) {
        throw DiagnosticError(
            "Ownership checking failed with " + std::to_string(diagnostics.size()) + " errors.",
            diagnostics);
    }
}

void OwnershipChecker::checkDecl(Decl* decl) {
    if (auto* fn = dynamic_cast<FnDecl*>(decl)) {
        checkFnDecl(fn);
    } else if (auto* impl = dynamic_cast<ImplementsDecl*>(decl)) {
        // Methods are lowered as functions, but their bodies are not top-level
        // declarations. Visit them here so ownership checks cover the same
        // source paths that sema and MIR already analyze/lower.
        for (auto& method : impl->methods) {
            checkFnDecl(method.get());
        }
    }
}

void OwnershipChecker::checkFnDecl(FnDecl* fn) {
    varStates.clear();
    pathReachable = true;
    scopeStack.clear();
    loopDepth = 0;
    collectLastUses(fn ? fn->body.get() : nullptr);
    enterScope(fn ? fn->body.get() : nullptr, ScopeKind::FunctionBoundary);

    const FunctionSignature* signature = semantic->lookupFunctionSignature(fn);
    if (signature) {
        size_t nonSelfParamIdx = 0;
        for (size_t i = 0; i < fn->params.size(); ++i) {
            // FunctionSignature stores the method receiver separately from
            // ordinary parameters. Keeping self out of paramTypes is also
            // what MIR lowering does, so ownership must use the same shape.
            const ResolvedType type = fn->params[i].isSelf
                ? (signature->receiverType.has_value() ? *signature->receiverType : makeUnknownType())
                : (nonSelfParamIdx < signature->paramTypes.size()
                    ? signature->paramTypes[nonSelfParamIdx++]
                    : makeUnknownType());
            defineTrackedVar(
                fn->params[i].name,
                TrackedVar{type, false, StorageState::Initialized, {}, std::nullopt});
        }
    }

    if (fn->body) {
        for (size_t i = 0; i < fn->body->statements.size(); ++i) {
            Stmt* stmt = fn->body->statements[i].get();
            if (signature && i + 1 == fn->body->statements.size() && signature->returnType.isOwned()) {
                if (auto* tail = dynamic_cast<ExprStmt*>(stmt); tail && tail->expr) {
                    const ResolvedType tailType = typeOfExpr(tail->expr.get());
                    if (tailType.isOwned()) {
                        checkExpr(tail->expr.get(), true);
                        continue;
                    }
                }
            }
            checkStmt(stmt);
        }
    }

    exitScope();
}

bool OwnershipChecker::rejectCaptureMove(
    const AstNode* node, const std::string& name, const TrackedVar& state) {
    if (!state.isClosureCapture || !isTrackedOwned(state.type)) {
        return false;
    }
    reportError(
        node,
        "Cannot move captured value `" + name +
            "` inside a closure that can be called more than once, because the first call would leave the capture empty. Hint: borrow the capture, clone it inside the closure, or move a fresh local value instead.");
    return true;
}

void OwnershipChecker::consumePatternSource(const Expr* expr) {
    const auto* source = dynamic_cast<const IdentExpr*>(expr);
    if (!source) {
        return;
    }

    const auto sourceIt = varStates.find(source->name);
    if (sourceIt == varStates.end() || !isDefinitelyInitialized(sourceIt->second.storageState)) {
        return;
    }

    auto& sourceState = sourceIt->second;
    recordDropFlagClear(expr, source->name, sourceState);
    // Picking/destructuring an owned payload out of a capture is a
    // capture move like any other: the next call would pick from an
    // empty capture.
    std::unordered_set<std::string> ownedVisiting;
    if (sourceState.isClosureCapture &&
        pickTypeContainsOwned(sourceState.type, ownedVisiting) &&
        rejectCaptureMove(source, source->name, sourceState)) {
        sourceState.storageState = StorageState::Moved;
        sourceState.activeBorrows.clear();
        return;
    }
    if (hasActiveBorrow(sourceState)) {
        if (const auto* borrow = firstActiveBorrow(sourceState)) {
            const auto origin = borrowOrigin(*borrow);
            if (origin.has_value() && origin->isValid()) {
                reportError(source->span, ownerMutationConflictMessage(source->name, *borrow, "move"),
                    "move occurs here", {DiagnosticLabel{*origin, "borrow starts here", {}}});
            } else {
                reportError(source, ownerMutationConflictMessage(source->name, *borrow, "move"));
            }
        } else {
            reportError(source, "Cannot move `" + source->name + "` while a view of it is still in use. Hint: finish using the view first, move a `clone()` instead, or restructure so the move happens after the view's scope ends.");
        }
        return;
    }

    sourceState.storageState = StorageState::Moved;
    sourceState.activeBorrows.clear();
}

void OwnershipChecker::registerTuplePatternBindings(const PickPattern* pattern, const ResolvedType& type) {
    if (!pattern) {
        return;
    }
    if (pattern->kind == PickPatternKind::Binding) {
        defineTrackedVar(
            pattern->name,
            TrackedVar{type, false, StorageState::Initialized, {}, std::nullopt, pattern->backendBindingKey});
        return;
    }
    if (pattern->kind != PickPatternKind::Tuple || type.name != "Tuple") {
        return;
    }

    for (size_t i = 0; i < pattern->elements.size() && i < type.params.size(); ++i) {
        registerTuplePatternBindings(pattern->elements[i].get(), type.params[i]);
    }
}


void OwnershipChecker::registerPickPatternBindings(
    const PickPattern* pattern, const ResolvedType& type, int depth, bool dropFlatWildcards,
    const BorrowToken* carrierBorrow) {
    if (!pattern) {
        return;
    }
    if (pattern->kind == PickPatternKind::Wildcard) {
        // A flat variant payload discarded with `_` is bound to the
        // switch slot named "_" by MIR lowering; tracking it here
        // schedules its drop at the end of the branch. Nested
        // wildcards are dropped by the decision-tree lowering over
        // payload temporaries instead.
        std::unordered_set<std::string> visiting;
        if (depth == 1 && dropFlatWildcards && pickTypeContainsOwned(type, visiting)) {
            defineTrackedVar(
                "_", TrackedVar{type, false, StorageState::Initialized, {}, std::nullopt, {}});
        }
        return;
    }
    if (pattern->kind == PickPatternKind::Binding) {
        TrackedVar state{type, false, StorageState::Initialized, {}, std::nullopt, pattern->backendBindingKey};
        if (carrierBorrow && isBorrowCarrierType(type)) {
            state.lexicalBorrow = *carrierBorrow;
        }
        defineTrackedVar(pattern->name, state);
        return;
    }
    if (pattern->kind == PickPatternKind::Tuple) {
        if (type.name != "Tuple") {
            return;
        }
        for (size_t i = 0; i < pattern->elements.size() && i < type.params.size(); ++i) {
            registerPickPatternBindings(pattern->elements[i].get(), type.params[i], depth + 1, dropFlatWildcards, carrierBorrow);
        }
        return;
    }
    const ChoiceInfo* choiceInfo = semantic ? semantic->lookupChoiceForType(type) : nullptr;
    if (!choiceInfo) {
        return;
    }
    const auto variantIt = choiceInfo->variants.find(pattern->name);
    if (variantIt == choiceInfo->variants.end()) {
        return;
    }
    const auto choiceBindings = buildTypeBindings(choiceInfo->typeParams, type.params);
    const auto& payloadTypes = variantIt->second.payloadTypes;
    for (size_t i = 0; i < pattern->elements.size() && i < payloadTypes.size(); ++i) {
        registerPickPatternBindings(
            pattern->elements[i].get(), substituteType(payloadTypes[i], choiceBindings), depth + 1,
            dropFlatWildcards, carrierBorrow);
    }
}

bool OwnershipChecker::pickTypeContainsOwned(
    const ResolvedType& type, std::unordered_set<std::string>& visiting, int depth) {
    // Choice and tuple types carry the Owned category as containers;
    // what matters is whether a payload inside them owns data.
    if (type.name == "Id" || type.name == "Span") {
        // Plain handles: Id stores no payload, Span is a borrowed
        // view, so Maybe[Id[T]] and Maybe[Span[T]] own nothing and
        // may be picked straight from a try_alloc/try_span call.
        return false;
    }
    const bool container = type.name == "Tuple" ||
        (semantic && semantic->lookupChoiceForType(type) != nullptr);
    if (!container && type.isOwned()) {
        return true;
    }
    for (const auto& param : type.params) {
        if (pickTypeContainsOwned(param, visiting)) {
            return true;
        }
    }
    const ChoiceInfo* choiceInfo = semantic ? semantic->lookupChoiceForType(type) : nullptr;
    // Growing generic recursion (`choice C[T] { node(Vec[C[Vec[T]]]) }`)
    // yields a new instantiation key per level; bound expansion depth.
    if (!choiceInfo || depth >= 128 ||
        !visiting.insert(type.describeQualified()).second) {
        return false;
    }
    const auto choiceBindings = buildTypeBindings(choiceInfo->typeParams, type.params);
    for (const auto& [tag, variant] : choiceInfo->variants) {
        for (const auto& payloadType : variant.payloadTypes) {
            if (pickTypeContainsOwned(substituteType(payloadType, choiceBindings), visiting, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace claw::frontend
