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
    moduleName = module ? module->name : std::string{};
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
    claimSummaryByKey.clear();
    claimSummaryUnknownKeys.clear();
    claimSummaryByName.clear();
    pendingParamClaimSeed.clear();
    pendingTypeBindingSeed.clear();
    pendingLiveClaimRoots.clear();
    claimTypeBindings.clear();
    claimRecheckVisited.clear();
    closureReturnClaimsByKey.clear();
    closureReturnClaimUnknownKeys.clear();
    closureEnvKnowledgeByKey.clear();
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

    computeFnClaimSummaries(module);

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
    // Provenance cached under this body's expressions
    // belongs to the previous check of it (a definition
    // check, or the caller an instantiation recheck was
    // entered from): under concrete type bindings the
    // same expression may prove a different candidate
    // set, so it is recomputed. The recheck saves and
    // restores the caller's cache whole.
    borrowProvenance.clear();
    pendingClosureCaptureFrames.clear();
    transientCarrierTokens.clear();
    pathReachable = true;
    scopeStack.clear();
    loopDepth = 0;
    deadBranchDepth = 0;
    // Claim summaries by name are per-function; an
    // instantiation recheck seeds the parameters it was
    // handed a proven claiming closure through.
    claimSummaryByName = pendingParamClaimSeed;
    pendingParamClaimSeed.clear();
    claimTypeBindings = pendingTypeBindingSeed;
    pendingTypeBindingSeed.clear();
    const std::set<std::string> liveClaimRoots =
        pendingLiveClaimRoots;
    pendingLiveClaimRoots.clear();
    // Binding-key claim records are per-function (keys
    // name bindings of this body only); clearing them
    // here keeps a definition check's unknown poison
    // from hiding an instantiation recheck's seeded
    // summary for the same binding.
    claimSummaryByKey.clear();
    claimSummaryUnknownKeys.clear();
    closureReturnClaimsByKey.clear();
    closureReturnClaimUnknownKeys.clear();
    closureEnvKnowledgeByKey.clear();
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
        const std::string identity =
            nominalTypeIdentity(moduleName, name);
        state.bindingIdentity = "static:" + identity;
        varStates[name] = state;
        // The root entry every static token keys on, by
        // identity: a forwarded claim of this root (a
        // `claim()` returning a downgraded handle) and a
        // direct `take()` then share one active-borrow list,
        // and an imported root seeds the same entry on
        // demand in acquireCarrierCandidateTokens.
        varStates[identity] = std::move(state);
    }
    // A recheck seeded with the roots the caller holds
    // live: a claim of one inside this body conflicts
    // exactly as a second live claim in the caller does.
    for (const std::string& root : liveClaimRoots) {
        TrackedVar& state = varStates[root];
        if (state.bindingIdentity.empty()) {
            state.bindingIdentity = "static:" + root;
            state.storageState = StorageState::Initialized;
        }
        BorrowToken token;
        token.rootName = root;
        token.viewKind = "ref mut";
        token.rootBindingIdentity = "static:" + root;
        state.activeBorrows.push_back(std::move(token));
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
            TrackedVar paramState;
            paramState.type = type;
            paramState.storageState = StorageState::Initialized;
            paramState.isParameter = true;
            defineTrackedVar(fn->params[i].name, paramState);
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
                reportError(source->span, ownerConflictMessage(source->name, *borrow, "move"),
                    "move occurs here", {DiagnosticLabel{*origin, "borrow starts here", {}}});
            } else {
                reportError(source, ownerConflictMessage(source->name, *borrow, "move"));
            }
        } else {
            reportError(source, "Cannot move `" + source->name + "` while a view of it is still in use. Hint: finish using the view first, move a `clone()` instead, or restructure so the move happens after the view's scope ends.");
        }
        return;
    }

    sourceState.storageState = StorageState::Moved;
    sourceState.activeBorrows.clear();
}

bool OwnershipChecker::pickBranchConsumesScrutinee(
    const std::vector<PickBranch>& branches, size_t branchIndex,
    const ResolvedType& pickedType) {
    const PickPattern* pattern = branches[branchIndex].pattern.get();
    const ChoiceInfo* choiceInfo =
        semantic ? semantic->lookupChoiceForType(pickedType) : nullptr;
    if (!choiceInfo) {
        return true;
    }
    const auto choiceBindings =
        buildTypeBindings(choiceInfo->typeParams, pickedType.params);
    const auto variantConsumes = [&](const std::string& name) {
        const auto variantIt = choiceInfo->variants.find(name);
        if (variantIt == choiceInfo->variants.end()) {
            return true;
        }
        for (const ResolvedType& payload :
             variantIt->second.payloadTypes) {
            std::unordered_set<std::string> visiting;
            if (pickTypeContainsOwned(
                    substituteType(payload, choiceBindings), visiting)) {
                return true;
            }
        }
        return false;
    };
    if (pattern && pattern->kind == PickPatternKind::Variant) {
        return variantConsumes(pattern->name);
    }
    if (pattern && pattern->kind == PickPatternKind::Wildcard) {
        // The wildcard matches exactly the variants no
        // earlier branch covers. When every remaining
        // variant is payload-less or plain-payload (the
        // `None` left after `Some(s)`), this branch moves
        // nothing out of the scrutinee, exactly like
        // spelling that variant by name; a remaining owned
        // payload is dropped by the branch, so the holder
        // stays consumed there.
        std::unordered_set<std::string> covered;
        for (size_t i = 0; i < branchIndex; ++i) {
            const PickPattern* earlier = branches[i].pattern.get();
            if (earlier &&
                earlier->kind == PickPatternKind::Variant) {
                covered.insert(earlier->name);
            }
        }
        for (const auto& [name, variant] : choiceInfo->variants) {
            (void)variant;
            if (!covered.contains(name) && variantConsumes(name)) {
                return true;
            }
        }
        return false;
    }
    // A binding catch-all or a missing pattern may match a
    // variant carrying owned storage.
    return true;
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
    const BorrowToken* carrierBorrow, const std::string& scrutineeCarrierKey,
    bool borrowed) {
    const bool columnBorrowed = borrowed || type.isView();
    if (!pattern) {
        return;
    }
    if (pattern->kind == PickPatternKind::Wildcard) {
        // A flat variant payload discarded with `_` is bound to the
        // switch slot named "_" by MIR lowering; tracking it here
        // schedules its drop at the end of the branch. Nested
        // wildcards are dropped by the decision-tree lowering over
        // payload temporaries instead. Under a borrowed scrutinee
        // the wildcard drops nothing: the owner still holds the
        // payload, so tracking it would double-free.
        std::unordered_set<std::string> visiting;
        if (!columnBorrowed && depth == 1 && dropFlatWildcards &&
            pickTypeContainsOwned(type, visiting)) {
            defineTrackedVar(
                "_", TrackedVar{type, false, StorageState::Initialized, {}, std::nullopt, {}});
        }
        return;
    }
    if (pattern->kind == PickPatternKind::Binding) {
        // Mirror sema's binding type exactly: under a borrowed
        // scrutinee an owned-containing payload is a read-only
        // `ref payload` view, so no drop is scheduled for it and
        // move/mutation through it hits the ordinary `ref` rules.
        const ResolvedType bindingType =
            columnBorrowed && semantic
                ? semantic->borrowedPickBindingType(type)
                : type;
        TrackedVar state{bindingType, false, StorageState::Initialized, {}, std::nullopt, pattern->backendBindingKey};
        if (carrierBorrow && isBorrowCarrierType(bindingType)) {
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
             isBorrowCarrierType(bindingType))) {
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
            registerPickPatternBindings(pattern->elements[i].get(), type.params[i], depth + 1, dropFlatWildcards, carrierBorrow, scrutineeCarrierKey, columnBorrowed);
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
            dropFlatWildcards, carrierBorrow, scrutineeCarrierKey, columnBorrowed);
    }
}

bool OwnershipChecker::pickTypeContainsOwned(
    const ResolvedType& type, std::unordered_set<std::string>& visiting, int depth) {
    (void)visiting;
    (void)depth;
    // One predicate, owned by sema, so the binding type sema
    // assigns, the drop ownership schedules, and the MIR
    // scrutinee-consumption stamp can never drift apart.
    return semantic ? semantic->pickTypeContainsOwned(type)
                    : type.isOwned();
}

bool OwnershipChecker::pickBindsBorrowedPayload(
    const std::vector<PickBranch>& branches,
    const ResolvedType& pickedType) {
    if (!pickedType.isView()) {
        return false;
    }
    const std::function<bool(const PickPattern*, const ResolvedType&, bool)>
        binds = [&](const PickPattern* pattern, const ResolvedType& type,
                    bool borrowed) -> bool {
        if (!pattern || pattern->kind == PickPatternKind::Wildcard) {
            return false;
        }
        const bool columnBorrowed = borrowed || type.isView();
        if (pattern->kind == PickPatternKind::Binding) {
            if (!columnBorrowed || !semantic) {
                return false;
            }
            const ResolvedType bindingType =
                semantic->borrowedPickBindingType(type);
            // A `ref payload` view, or a payload that already
            // carries a borrow stored in the scrutinee (ref T,
            // Span, Maybe[ref T]): both read storage the owner
            // could free by replacing the scrutinee value.
            return bindingType.isView() || typeCarriesBorrow(bindingType);
        }
        if (pattern->kind == PickPatternKind::Tuple) {
            if (type.name != "Tuple") {
                return false;
            }
            for (size_t i = 0;
                 i < pattern->elements.size() && i < type.params.size();
                 ++i) {
                if (binds(pattern->elements[i].get(), type.params[i],
                          columnBorrowed)) {
                    return true;
                }
            }
            return false;
        }
        const ChoiceInfo* choiceInfo =
            semantic ? semantic->lookupChoiceForType(type) : nullptr;
        if (!choiceInfo) {
            return false;
        }
        const auto variantIt = choiceInfo->variants.find(pattern->name);
        if (variantIt == choiceInfo->variants.end()) {
            return false;
        }
        const auto choiceBindings =
            buildTypeBindings(choiceInfo->typeParams, type.params);
        const auto& payloadTypes = variantIt->second.payloadTypes;
        for (size_t i = 0;
             i < pattern->elements.size() && i < payloadTypes.size();
             ++i) {
            if (binds(pattern->elements[i].get(),
                      substituteType(payloadTypes[i], choiceBindings),
                      columnBorrowed)) {
                return true;
            }
        }
        return false;
    };
    for (const PickBranch& branch : branches) {
        if (binds(branch.pattern.get(), pickedType, true)) {
            return true;
        }
    }
    return false;
}

std::vector<BorrowToken> OwnershipChecker::acquirePickGuardBorrows(
    Expr* scrutinee, const std::string& scrutineeCarrierKey,
    std::optional<BorrowToken>& carrierBorrow) {
    // Guard every candidate owner the named carrier may borrow:
    // the tokens already tagged with the carrier's key (a local
    // view, a merged may-set), cloned read-only and nested under
    // the carrier's own borrow so acquiring them does not
    // conflict with the `ref mut` scrutinee they guard against.
    // A parameter carrier has no tagged token; its root is the
    // parameter itself, which is exactly what a write through
    // the parameter would mutate.
    std::vector<BorrowToken> sources;
    if (!scrutineeCarrierKey.empty()) {
        for (const auto& [ownerName, ownerState] : varStates) {
            (void)ownerName;
            for (const BorrowToken& active : ownerState.activeBorrows) {
                if (active.carrierBindingKey == scrutineeCarrierKey) {
                    sources.push_back(active);
                }
            }
        }
    }
    if (sources.empty()) {
        if (auto token = resolveBorrowPath(scrutinee)) {
            sources.push_back(*token);
        }
    }
    std::vector<BorrowToken> acquired;
    for (BorrowToken source : sources) {
        BorrowToken guard = source;
        guard.viewKind = "ref";
        if (source.borrowId != 0 &&
            std::find(guard.reborrowAncestorIds.begin(),
                      guard.reborrowAncestorIds.end(),
                      source.borrowId) ==
                guard.reborrowAncestorIds.end()) {
            guard.reborrowAncestorIds.push_back(source.borrowId);
        }
        guard.borrowId = nextBorrowId++;
        // Synthetic carrier key: the guard is released after the
        // pick, so pattern-binding token cloning (keyed by the
        // scrutinee carrier) must not clone it into a binding
        // token that outlives the branch.
        guard.carrierBindingKey =
            "$pick-guard-" + std::to_string(guard.borrowId);
        if (acquireBorrowToken(guard, scrutinee)) {
            acquired.push_back(guard);
        }
    }
    if (!carrierBorrow.has_value() && !acquired.empty()) {
        carrierBorrow = acquired.front();
    }
    return acquired;
}

} // namespace claw::frontend
