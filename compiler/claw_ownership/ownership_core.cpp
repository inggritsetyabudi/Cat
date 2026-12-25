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
    // One conflict can be seen twice at the same span (the
    // transient receiver borrow of `pool.take()` and the
    // carrier acquiring its `ref mut` result); the tutor says
    // it once.
    for (const Diagnostic& existing : diagnostics) {
        if (existing.message == msg && existing.span.line == span.line &&
            existing.span.column == span.column &&
            existing.span.length == span.length) {
            return;
        }
    }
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
    orphanedCaptureTokens.clear();
    staticPoolTypes.clear();
    for (auto& decl : module->declarations) {
        // Read the declared type node directly: sema has exited
        // its module scope by the time ownership runs, so the
        // static's symbol is no longer reachable through it.
        // Ownership only needs the root to be a Pool; the payload
        // shape was already validated by sema.
        if (auto* stat = dynamic_cast<StaticDecl*>(decl.get());
            stat && stat->type && stat->type->name == "Pool" &&
            stat->type->viewKind.empty()) {
            ResolvedType type;
            type.name = "Pool";
            type.category = TypeCategory::Owned;
            staticPoolTypes[stat->name] = std::move(type);
        }
    }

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
    orphanedCaptureTokens.clear();
    pathReachable = true;
    scopeStack.clear();
    loopDepth = 0;
    collectLastUses(fn ? fn->body.get() : nullptr);
    // Seed static Pool roots outside every scope frame: the
    // state exists only so `take()` handles borrow a tracked
    // root (see staticPoolTypes); it is never dropped, moved,
    // or assigned through this entry, and a parameter or local
    // of the same name shadows it through the usual
    // previous-state record.
    for (const auto& [name, type] : staticPoolTypes) {
        TrackedVar state;
        state.type = type;
        state.storageState = StorageState::Initialized;
        state.bindingIdentity = "static:" + name;
        varStates[name] = std::move(state);
    }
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
                        const size_t closureFrameDepth =
                            pendingClosureCaptureFrames.size();
                        checkExpr(tail->expr.get(), true);
                        // An implicit tail return escapes exactly
                        // like `return`: a borrow-capture closure
                        // inside the returned value (a container
                        // payload, a generic identity result)
                        // cannot outlive this frame.
                        checkReturnClosureEscape(
                            tail, tail->expr.get(), closureFrameDepth);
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
    const BorrowToken* carrierBorrow, const std::string& scrutineeCarrierKey) {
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
        // A payload holding a borrow-capture closure adopts the
        // scrutinee carrier's capture tokens, so assigning the
        // payload to an outer binding or returning it is the
        // same escape as assigning the container itself. A
        // borrow-carrier payload likewise clones every token
        // the scrutinee carrier acquired (a merge of two
        // owners, an unproven call with two borrow inputs):
        // the payload binding's candidate set is then the
        // whole may-set, not only the representative lexical
        // token, so re-wrapping the payload into an outer
        // carrier keeps every candidate guarded. A single
        // scrutinee token needs no clone: the lexical
        // inheritance above already names the whole set, and
        // cloning it would duplicate a unique mutable view
        // (`try_span` on a `ref mut` receiver) into two
        // conflicting `ref mut` tokens.
        if (!scrutineeCarrierKey.empty() &&
            !pattern->backendBindingKey.empty() &&
            pattern->backendBindingKey != scrutineeCarrierKey &&
            (typeContainsFnDeep(type) ||
             isBorrowCarrierType(type))) {
            std::vector<std::pair<std::string, BorrowToken>> clones;
            for (const auto& [ownerName, ownerState] : varStates) {
                for (const BorrowToken& active : ownerState.activeBorrows) {
                    if (active.carrierBindingKey == scrutineeCarrierKey) {
                        BorrowToken clone = active;
                        clone.borrowId = nextBorrowId++;
                        clone.carrierBindingKey = pattern->backendBindingKey;
                        clones.emplace_back(ownerName, std::move(clone));
                    }
                }
            }
            if (typeContainsFnDeep(type) || clones.size() > 1) {
                for (auto& [ownerName, clone] : clones) {
                    varStates[ownerName].activeBorrows.push_back(
                        std::move(clone));
                }
            }
        }
        return;
    }
    if (pattern->kind == PickPatternKind::Tuple) {
        if (type.name != "Tuple") {
            return;
        }
        for (size_t i = 0; i < pattern->elements.size() && i < type.params.size(); ++i) {
            registerPickPatternBindings(pattern->elements[i].get(), type.params[i], depth + 1, dropFlatWildcards, carrierBorrow, scrutineeCarrierKey);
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
            dropFlatWildcards, carrierBorrow, scrutineeCarrierKey);
    }
}

bool OwnershipChecker::pickTypeContainsOwned(
    const ResolvedType& type, std::unordered_set<std::string>& visiting, int depth) {
    // Choice and tuple types carry the Owned category as containers;
    // what matters is whether a payload inside them owns data.
    const bool container = type.name == "Tuple" ||
        (semantic && semantic->lookupChoiceForType(type) != nullptr);
    if (type.name == "Id" || type.name == "Span" ||
        (type.isView() && !container)) {
        // Plain handles and borrowed views: Id stores no
        // payload, and Span / ref T / Str own nothing even when
        // the referent is owned, so Maybe[Id[T]], Maybe[Span[T]]
        // and the Map.get result Maybe[ref Vec[T]] own nothing
        // and may be picked straight from a try_alloc/try_span
        // call. Recursing into such a view's parameters would
        // mistake the owner's data for the carrier's. A view
        // of a choice/tuple is different: the pattern
        // destructures inside the referent, so
        // ref Result[String, E] still contains the owned
        // payload it would move out.
        return false;
    }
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
