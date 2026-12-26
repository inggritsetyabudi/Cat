#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <limits>

namespace claw::frontend {

using namespace ownership_detail;

void OwnershipChecker::acquireView(Expr* expr, const ResolvedType& viewType, bool spanReceiver) {
    // A carrier temporary whose may-set names several owners
    // (a branch merge passed by value, an unproven contract
    // call) is held across the remaining arguments and the
    // call: guard every candidate owner, not only the one
    // resolved token, so a later `ref mut` argument aliasing
    // any candidate conflicts at `check`.
    if (!spanReceiver && isBorrowCarrierType(viewType) &&
        carrierNeedsCandidateTokens(expr)) {
        auto acquired = acquireCarrierCandidateTokens(
            expr, viewType, {}, expr,
            scopeStack.empty() ? 0 : scopeStack.size() - 1,
            false);
        if (!acquired.empty()) {
            auto& held = transientCarrierTokens[expr];
            held.insert(held.end(), acquired.begin(),
                        acquired.end());
        }
        return;
    }
    if (const auto token = resolveBorrowToken(expr, viewType, spanReceiver)) {
        acquireBorrowToken(*token, expr);
    }
}

void OwnershipChecker::releaseView(Expr* expr, const ResolvedType& viewType, bool spanReceiver) {
    if (const auto held = transientCarrierTokens.find(expr);
        held != transientCarrierTokens.end()) {
        for (const BorrowToken& token : held->second) {
            releaseBorrowTokenById(token);
        }
        transientCarrierTokens.erase(held);
        return;
    }
    if (const auto token = resolveBorrowToken(expr, viewType, spanReceiver)) {
        releaseBorrowToken(*token);
    }
}

void OwnershipChecker::acquireReceiverView(Expr* expr, const ResolvedType& viewType) {
    // A merged/unproven carrier receiver guards every
    // candidate owner across the call's arguments, exactly
    // like a carrier argument above.
    if (isBorrowCarrierType(viewType) &&
        carrierNeedsCandidateTokens(expr)) {
        auto acquired = acquireCarrierCandidateTokens(
            expr, viewType, {}, expr,
            scopeStack.empty() ? 0 : scopeStack.size() - 1,
            false);
        if (!acquired.empty()) {
            auto& held = transientCarrierTokens[expr];
            held.insert(held.end(), acquired.begin(),
                        acquired.end());
        }
        return;
    }
    auto token = resolveBorrowToken(expr, viewType);
    if (!token.has_value()) {
        return;
    }
    const ResolvedType receiverExprType = typeOfExpr(expr);
    if (receiverExprType.isView()) {
        if (const auto source = resolveSpanReborrowSource(expr);
            source.has_value() && source->hasLexicalChain &&
            !(token->viewKind == "ref mut" && source->viewKind != "ref mut")) {
            token->reborrowAncestorIds = source->ancestorIds;
        }
    }
    acquireBorrowToken(*token, expr);
}

void OwnershipChecker::releaseReceiverView(Expr* expr, const ResolvedType& viewType) {
    if (const auto held = transientCarrierTokens.find(expr);
        held != transientCarrierTokens.end()) {
        for (const BorrowToken& token : held->second) {
            releaseBorrowTokenById(token);
        }
        transientCarrierTokens.erase(held);
        return;
    }
    if (const auto token = resolveBorrowToken(expr, viewType)) {
        releaseBorrowToken(*token);
    }
}

bool OwnershipChecker::carrierNeedsCandidateTokens(
    Expr* source) const {
    // A view-shape value carries borrowed fields without a
    // top-level carrier spelling; its candidate owners guard
    // the binding exactly like a Span/Str carrier's do.
    if (!source || !typeCarriesBorrow(typeOfExpr(source))) {
        return false;
    }
    if (callResultSourceUnproven(source) ||
        operatorResultSourceUnproven(source)) {
        return true;
    }
    const auto candidates = borrowCandidateSet(source);
    if (typeContainsFnDeep(typeOfExpr(source))) {
        // A borrow carrier containing an fn (`Span[fn]`,
        // `ref Vec[fn]`, `ref fn`) guards the whole proven
        // candidate set: the owner place the view borrows
        // plus any capture owners tagged on it. The
        // single-token path would name only one of those, so
        // a one-candidate set still takes this path; an
        // unproven set keeps the conservative slot token.
        return candidates.has_value();
    }
    if (!candidates.has_value()) {
        return false;
    }
    if (candidates->size() > 1) {
        return true;
    }
    // A single candidate confined to a field path by a
    // callee return equation (`self.values.span()` through
    // a contract dispatch): the representative token would
    // name the whole owner root and block disjoint-field
    // mutation, so guard the confined candidate instead.
    if (candidates->size() == 1 &&
        !candidates->front().accessPath.empty() &&
        (dynamic_cast<CallExpr*>(source) ||
         dynamic_cast<BinaryExpr*>(source))) {
        return true;
    }
    // A single static Pool claim temporary (`use(claim())`
    // beside a live claim, two claim arguments in one call)
    // has no representative input token to hold: the claim
    // token itself is the guard across the remaining
    // arguments and the call.
    return candidates->size() == 1 &&
        candidates->front().rootBindingIdentity.rfind(
            "static:", 0) == 0;
}

void OwnershipChecker::releaseBorrowTokenById(
    const BorrowToken& token) {
    if (token.borrowId == 0 ||
        token.rootBindingIdentity.empty()) {
        return;
    }
    const auto it = varStates.find(token.rootName);
    if (it == varStates.end() ||
        it->second.bindingIdentity !=
            token.rootBindingIdentity) {
        return;
    }
    auto& borrows = it->second.activeBorrows;
    borrows.erase(
        std::remove_if(
            borrows.begin(), borrows.end(),
            [&](const BorrowToken& active) {
                return active.borrowId == token.borrowId;
            }),
        borrows.end());
}

std::optional<std::string> OwnershipChecker::borrowCarrierVariant(
    const Expr* expr) const {
    if (!expr || !semantic) return std::nullopt;
    const auto it = semantic->result().choiceConstructors.find(expr);
    if (it == semantic->result().choiceConstructors.end() ||
        !(isBorrowedStrMaybeType(it->second.resultType) ||
          isBorrowedSpanMaybeType(it->second.resultType) ||
          isBorrowedArenaResultType(it->second.resultType))) {
        return std::nullopt;
    }
    return it->second.variantName;
}

bool OwnershipChecker::isStaticBorrowExpr(Expr* expr) const {
    if (!expr) return false;
    const auto cached = borrowProvenance.find(expr);
    if (cached != borrowProvenance.end()) return cached->second.isStaticBorrow;
    if (dynamic_cast<StringExpr*>(expr)) return true;
    // A payload-less carrier borrows no owner, and a carrier
    // wrapping a static payload borrows none either: `None`,
    // `Fail(...)`, and `Some("static")` merge with a
    // view-carrying branch without adding an owner.
    if (const auto variant = borrowCarrierVariant(expr)) {
        if (*variant == "None" || *variant == "Fail") return true;
        if ((*variant == "Some" || *variant == "Ok") &&
            dynamic_cast<CallExpr*>(expr) &&
            dynamic_cast<CallExpr*>(expr)->args.size() == 1) {
            return isStaticBorrowExpr(
                dynamic_cast<CallExpr*>(expr)->args.front().get());
        }
        return false;
    }
    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const auto it = varStates.find(ident->name);
        return it != varStates.end() && it->second.isStaticBorrow;
    }
    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr))
        return isStaticBorrowExpr(borrow->target.get());
    if (auto* binary = dynamic_cast<BinaryExpr*>(expr)) {
        // A body-proven static operator return borrows no
        // owner, like a proven static call.
        const FunctionSignature* signature =
            resolveOperatorSignature(binary);
        return signature && signature->viewReturnSourceProven &&
            signature->hasViewReturnSourceSummary() &&
            signature->viewReturnSources().empty();
    }
    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        const auto tail = [](const BlockStmt* block) -> Expr* {
            if (!block || block->statements.empty()) return nullptr;
            auto* stmt = dynamic_cast<ExprStmt*>(block->statements.back().get());
            return stmt ? stmt->expr.get() : nullptr;
        };
        return isStaticBorrowExpr(tail(ifExpr->thenBlock.get())) &&
            isStaticBorrowExpr(tail(ifExpr->elseBlock.get()));
    }
    if (auto* pick = dynamic_cast<PickExpr*>(expr)) {
        return !pick->branches.empty() && std::all_of(pick->branches.begin(), pick->branches.end(),
            [&](const PickBranch& branch) {
                if (!branch.body || branch.body->statements.empty()) return false;
                auto* stmt = dynamic_cast<ExprStmt*>(branch.body->statements.back().get());
                return stmt && isStaticBorrowExpr(stmt->expr.get());
            });
    }
    return false;
}

namespace {

// Candidate identity is the owner binding plus access path:
// the same owner reached through two borrow-typed inputs
// (`inner2(ref v, ref v)`) is one candidate, while two
// fields of one owner stay two, exactly as branch tokens
// compare. View kind and borrow id are not identity.
void addBorrowCandidate(std::vector<BorrowToken>& candidates,
                        const BorrowToken& token) {
    for (const BorrowToken& existing : candidates) {
        if (existing.rootBindingIdentity ==
                token.rootBindingIdentity &&
            existing.accessPath == token.accessPath) {
            return;
        }
    }
    candidates.push_back(token);
}

bool borrowCandidatesUsable(
    const std::vector<BorrowToken>& candidates) {
    return std::all_of(
        candidates.begin(), candidates.end(),
        [](const BorrowToken& token) {
            return !token.rootBindingIdentity.empty();
        });
}

// Exclusive root tokens for a signature's evaluated static
// Pool claims: `ref mut` whatever the returned view kind,
// because the claim itself is the one exclusive handle --
// downgrading the view to a shared `ref` does not make a
// second live claim legal. The root keys on the claim
// identity (`src.lib::pool`), never on a local name another
// module's same-named static could collide with.
void addStaticClaimCandidates(
    std::vector<BorrowToken>& candidates,
    const FunctionSignature* signature) {
    if (!signature) {
        return;
    }
    for (const std::string& claim :
         signature->viewReturnStaticClaims) {
        BorrowToken token;
        token.rootName = claim;
        token.viewKind = "ref mut";
        token.rootBindingIdentity = "static:" + claim;
        addBorrowCandidate(candidates, token);
    }
}

// Input expressions a call result may borrow from when the
// callee summary is exact: a builtin receiver/argument
// source, a body-proven return may-set (local fixpoint or
// export walk, however many parameters it names), or a
// static return with no borrow-typed input at all (empty
// list). Nullopt when the summary is conservative (a
// contract bound, an unproven export) or absent (closure,
// foreign): the caller then keeps every candidate input
// borrowed. A method's may-set counts `self` as source 0.
struct CallSourceInput {
    Expr* expr = nullptr;
    // Field/index paths of the callee parameter the result
    // is confined to, when the return equation proved them
    // (`self.values.span()`); nullopt borrows the whole
    // input root.
    std::optional<std::set<std::vector<std::string>>> paths;
};

std::optional<std::vector<CallSourceInput>> callSourceInputExprs(
    CallExpr* call, const FunctionSignature* signature,
    const std::optional<MethodSignature>& methodSignature) {
    auto* member = dynamic_cast<MemberExpr*>(call->callee.get());
    if (methodSignature.has_value() && methodSignature->isBuiltin) {
        if (methodSignature->viewReturnFromReceiver && member) {
            return std::vector<CallSourceInput>{
                {member->object.get(), std::nullopt}};
        }
        if (methodSignature->viewReturnSourceArg.has_value() &&
            *methodSignature->viewReturnSourceArg < call->args.size()) {
            return std::vector<CallSourceInput>{{call->args[
                *methodSignature->viewReturnSourceArg].get(),
                std::nullopt}};
        }
        return std::nullopt;
    }
    const FunctionSignature* sig =
        methodSignature.has_value() ? &methodSignature->function
                                    : signature;
    if (!sig || sig->externalInfo.has_value()) {
        return std::nullopt;
    }
    if (!sig->viewReturnSourceProven && !sig->viewReturnIsStatic()) {
        if (sig->scopeReturnSourceParam.has_value() &&
            *sig->scopeReturnSourceParam !=
                std::numeric_limits<size_t>::max() &&
            *sig->scopeReturnSourceParam < call->args.size()) {
            return std::vector<CallSourceInput>{{call->args[
                *sig->scopeReturnSourceParam].get(), std::nullopt}};
        }
        return std::nullopt;
    }
    std::vector<CallSourceInput> inputs;
    const bool methodReceiver =
        methodSignature.has_value() && sig->receiverType.has_value();
    for (const size_t source : sig->viewReturnSources()) {
        CallSourceInput input;
        if (const auto paths =
                sig->viewReturnSourcePaths.find(source);
            paths != sig->viewReturnSourcePaths.end()) {
            input.paths = paths->second;
        }
        if (methodReceiver && source == 0 && member) {
            input.expr = member->object.get();
        } else {
            const size_t argIndex = methodReceiver ? source - 1 : source;
            if (argIndex >= call->args.size()) {
                return std::nullopt;
            }
            input.expr = call->args[argIndex].get();
        }
        inputs.push_back(std::move(input));
    }
    return inputs;
}

} // namespace

OwnershipChecker::ClosureEnvKnowledge
OwnershipChecker::closureEnvKnowledgeOf(const Expr* expr) const {
    if (!expr) {
        return ClosureEnvKnowledge::Unknown;
    }
    const auto combine = [](ClosureEnvKnowledge left,
                            ClosureEnvKnowledge right) {
        if (left == ClosureEnvKnowledge::Unknown ||
            right == ClosureEnvKnowledge::Unknown) {
            return ClosureEnvKnowledge::Unknown;
        }
        if (left == ClosureEnvKnowledge::ProvenEnvMay ||
            right == ClosureEnvKnowledge::ProvenEnvMay) {
            return ClosureEnvKnowledge::ProvenEnvMay;
        }
        return ClosureEnvKnowledge::ProvenNoEnv;
    };
    if (const auto* closure =
            dynamic_cast<const ClosureExpr*>(expr)) {
        if (!closure->isMove) {
            // Borrow captures root at their owners (tagged
            // capture tokens), never at the closure slot.
            return ClosureEnvKnowledge::ProvenNoEnv;
        }
        for (const ClosureCapture& capture : closure->captures) {
            const auto found = varStates.find(capture.name);
            if (found == varStates.end()) {
                return ClosureEnvKnowledge::Unknown;
            }
            const ResolvedType& type = found->second.type;
            if (type.isOwned() && !type.isPlain() &&
                !type.isView() && !isBorrowCarrierType(type)) {
                return ClosureEnvKnowledge::ProvenEnvMay;
            }
        }
        return ClosureEnvKnowledge::ProvenNoEnv;
    }
    if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        const auto found =
            closureEnvKnowledgeByKey.find(ident->backendBindingKey);
        return found == closureEnvKnowledgeByKey.end()
            ? ClosureEnvKnowledge::Unknown
            : found->second;
    }
    const auto branchTail = [](const BlockStmt* block) -> const Expr* {
        if (!block || block->statements.empty()) return nullptr;
        const auto* stmt =
            dynamic_cast<const ExprStmt*>(block->statements.back().get());
        return stmt ? stmt->expr.get() : nullptr;
    };
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        return combine(
            closureEnvKnowledgeOf(branchTail(ifExpr->thenBlock.get())),
            closureEnvKnowledgeOf(branchTail(ifExpr->elseBlock.get())));
    }
    if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
        ClosureEnvKnowledge result =
            ClosureEnvKnowledge::ProvenNoEnv;
        for (const PickBranch& branch : pick->branches) {
            result = combine(
                result,
                closureEnvKnowledgeOf(branchTail(branch.body.get())));
        }
        return pick->branches.empty()
            ? ClosureEnvKnowledge::Unknown
            : result;
    }
    if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // A returned closure's environment is owned by the
        // returned value (a move capture inside the callee)
        // or travels with an Fn argument it hands back; the
        // adopting slot is the root either way. Only an
        // argument proven no-env keeps the result proven.
        ClosureEnvKnowledge result =
            ClosureEnvKnowledge::ProvenEnvMay;
        bool sawFnArg = false;
        for (const auto& arg : call->args) {
            if (typeContainsFnDeep(typeOfExpr(arg.get()))) {
                const ClosureEnvKnowledge argKnowledge =
                    closureEnvKnowledgeOf(arg.get());
                result = sawFnArg ? combine(result, argKnowledge)
                                  : argKnowledge;
                sawFnArg = true;
            }
        }
        return result;
    }
    if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        ClosureEnvKnowledge result =
            ClosureEnvKnowledge::ProvenNoEnv;
        for (const auto& element : tuple->elements) {
            if (typeContainsFnDeep(typeOfExpr(element.get()))) {
                result = combine(
                    result, closureEnvKnowledgeOf(element.get()));
            }
        }
        return result;
    }
    if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        ClosureEnvKnowledge result =
            ClosureEnvKnowledge::ProvenNoEnv;
        for (const auto& element : array->elements) {
            if (typeContainsFnDeep(typeOfExpr(element.get()))) {
                result = combine(
                    result, closureEnvKnowledgeOf(element.get()));
            }
        }
        return result;
    }
    if (const auto* shape =
            dynamic_cast<const ShapeInitExpr*>(expr)) {
        ClosureEnvKnowledge result =
            ClosureEnvKnowledge::ProvenNoEnv;
        for (const auto& field : shape->fields) {
            if (typeContainsFnDeep(typeOfExpr(field.value.get()))) {
                result = combine(
                    result, closureEnvKnowledgeOf(field.value.get()));
            }
        }
        return result;
    }
    if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return closureEnvKnowledgeOf(borrow->target.get());
    }
    return ClosureEnvKnowledge::Unknown;
}


// Static Pool claims a closure value's call result is
// proven to carry: the depth-1 roots of its nested
// claim summary (ownership_claims.cpp), which propagates
// through a maker returning the closure, triple nesting,
// a generic or parameter forwarder, and a field holding
// it, exactly as a direct `claim()` result is stamped.
// Unknown provenance stays unknown and is never stamped
// by guessing which static the closure might claim.
std::optional<std::vector<BorrowToken>>
OwnershipChecker::closureReturnStaticClaims(
    const Expr* source) const {
    if (!source) {
        return std::nullopt;
    }
    const FnClaimSummary summary =
        resolveClaimDispatches(claimSummaryOf(source));
    if (summary.unknown || !summary.dispatches.empty()) {
        return std::nullopt;
    }
    // A symbolic parameter dependency at depth 1 (a
    // closure forwarding an input closure's claim, in a
    // definition checked before instantiation) names no
    // concrete root yet; the instantiation recheck seeds
    // it. Stamping nothing here would call it proven
    // empty, so it stays unknown.
    if (const auto pathIt = summary.paramDeps.find("");
        pathIt != summary.paramDeps.end() &&
        (pathIt->second.contains(0) ||
         pathIt->second.contains(1))) {
        return std::nullopt;
    }
    std::vector<BorrowToken> claims;
    const auto pathIt = summary.claims.find("");
    if (pathIt != summary.claims.end()) {
        if (const auto depthIt = pathIt->second.find(1);
            depthIt != pathIt->second.end()) {
            for (const std::string& root : depthIt->second) {
                BorrowToken token;
                token.rootName = root;
                token.viewKind = "ref mut";
                token.rootBindingIdentity = "static:" + root;
                claims.push_back(std::move(token));
            }
        }
    }
    return claims;
}


std::optional<BorrowToken>
OwnershipChecker::ownerPlaceToken(Expr* expr) const {
    if (!expr) {
        return std::nullopt;
    }
    const ResolvedType type = typeOfExpr(expr);
    if (type.isView()) {
        return std::nullopt;
    }
    static const std::unordered_set<std::string> storageOwners = {
        "Vec", "Array", "Map", "Set", "Queue", "Arena", "Pool"};
    const bool storageOwner = storageOwners.count(type.name) ||
        (semantic && semantic->lookupShapeForType(type));
    if (!storageOwner) {
        return std::nullopt;
    }
    const auto token = resolveBorrowPath(expr);
    if (!token.has_value() || token->rootBindingIdentity.empty()) {
        return std::nullopt;
    }
    return token;
}

std::optional<std::vector<BorrowToken>>
OwnershipChecker::borrowCandidateSet(Expr* expr) const {
    if (!expr) return std::nullopt;
    if (const auto cached = borrowProvenance.find(expr);
        cached != borrowProvenance.end() &&
        cached->second.candidatesKnown) {
        return cached->second.candidates;
    }
    // A payload-less/static carrier borrows no owner: the
    // empty may-set is proven, so it adds nothing to a merge.
    if (isStaticBorrowExpr(expr)) {
        return std::vector<BorrowToken>{};
    }
    if (const auto variant = borrowCarrierVariant(expr)) {
        auto* call = dynamic_cast<CallExpr*>(expr);
        if ((*variant == "Some" || *variant == "Ok") && call &&
            call->args.size() == 1) {
            return borrowCandidateSet(call->args.front().get());
        }
        return std::nullopt;
    }
    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const auto it = varStates.find(ident->name);
        if (it == varStates.end()) return std::nullopt;
        if (it->second.isStaticBorrow) {
            return std::vector<BorrowToken>{};
        }
        // Every token this binding acquired as a carrier: a
        // multi-candidate call result tags one token per
        // candidate owner with the binding key, and a
        // borrow-capture closure tags its capture tokens the
        // same way. The lexical token alone names only the
        // first candidate.
        std::vector<BorrowToken> candidates;
        if (!ident->backendBindingKey.empty()) {
            for (const auto& [ownerName, ownerState] : varStates) {
                (void)ownerName;
                for (const BorrowToken& active :
                     ownerState.activeBorrows) {
                    if (active.carrierBindingKey ==
                        ident->backendBindingKey) {
                        addBorrowCandidate(candidates, active);
                    }
                }
            }
        }
        if (isBorrowCarrierType(it->second.type) &&
            typeContainsFnDeep(it->second.type)) {
            // A view carrier that merely contains an fn in its
            // payload (`Span[fn]`, `Maybe[Span[fn]]`,
            // `ref Vec[fn]`, `Result[ref fn, ArenaError]`)
            // borrows its owner place first: the lexical token
            // when the binding acquired one, else the parameter
            // slot itself, exactly like the same carrier over a
            // plain payload. Capture tokens tagged on the
            // binding (a `ref` to a borrow-capture closure)
            // guard their captured owners in addition, never
            // instead: the closure provenance below names only
            // captures, so a non-capturing payload proved the
            // empty set and the span guarded no owner at all
            // (push under a live `Span[fn]` passed `check`).
            if (it->second.lexicalBorrow.has_value()) {
                addBorrowCandidate(
                    candidates, *it->second.lexicalBorrow);
            } else if (candidates.empty() &&
                       isBorrowRootType(it->second.type)) {
                BorrowToken token;
                token.rootName = ident->name;
                token.rootBindingIdentity =
                    it->second.bindingIdentity;
                addBorrowCandidate(candidates, token);
            }
            if (!borrowCandidatesUsable(candidates)) {
                return std::nullopt;
            }
            return candidates;
        }
        if (typeContainsFnDeep(it->second.type)) {
            // A closure value's candidates are its captures
            // plus, when it may hold an owned environment,
            // the closure slot itself: a call result may
            // point into that environment, so dropping or
            // rebinding the slot under the result conflicts.
            // A proven no-environment literal (borrow, static,
            // plain, or carrier-only captures) adds no slot
            // root, so rebinding it under a live result stays
            // legal. An unknown environment (parameter,
            // payload) with no tagged captures stays unproven
            // here and merges stay conservative; acquire adds
            // the slot root conservatively.
            const ClosureEnvKnowledge knowledge =
                closureEnvKnowledgeOf(ident);
            if (knowledge == ClosureEnvKnowledge::ProvenNoEnv) {
                if (!borrowCandidatesUsable(candidates)) {
                    return std::nullopt;
                }
                return candidates;
            }
            if (it->second.type.name == "Fn" &&
                (knowledge == ClosureEnvKnowledge::ProvenEnvMay ||
                 !candidates.empty())) {
                BorrowToken slot;
                slot.rootName = ident->name;
                slot.viewKind = "ref";
                slot.rootBindingIdentity = it->second.bindingIdentity;
                addBorrowCandidate(candidates, slot);
                if (!borrowCandidatesUsable(candidates)) {
                    return std::nullopt;
                }
                return candidates;
            }
            return std::nullopt;
        }
        if (it->second.lexicalBorrow.has_value()) {
            addBorrowCandidate(
                candidates, *it->second.lexicalBorrow);
        }
        if (!candidates.empty()) {
            if (!borrowCandidatesUsable(candidates)) {
                return std::nullopt;
            }
            return candidates;
        }
        if (isBorrowRootType(it->second.type)) {
            BorrowToken token;
            token.rootName = ident->name;
            token.rootBindingIdentity =
                it->second.bindingIdentity;
            if (!borrowCandidatesUsable({token})) {
                return std::nullopt;
            }
            return std::vector<BorrowToken>{token};
        }
        return std::nullopt;
    }
    if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        auto candidates = borrowCandidateSet(member->object.get());
        if (!candidates.has_value()) return std::nullopt;
        if (candidates->empty()) {
            // Projection of a proven-no-capture fn container
            // (`holder.fs` over a non-capturing `Vec[fn]`):
            // the field place itself is the owner a derived
            // view borrows, so the empty capture set must not
            // propagate as a proven no-owner set.
            if (const auto place = resolveBorrowPath(expr);
                place.has_value() &&
                !place->rootBindingIdentity.empty()) {
                return std::vector<BorrowToken>{*place};
            }
            return candidates;
        }
        if (!typeContainsFnDeep(typeOfExpr(member))) {
            for (BorrowToken& token : *candidates) {
                token.accessPath.push_back(member->member);
            }
        }
        return candidates;
    }
    if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        auto candidates = borrowCandidateSet(index->object.get());
        if (!candidates.has_value()) return std::nullopt;
        if (candidates->empty()) {
            // Element place of a proven-no-capture fn
            // container (`fs[0]`, `bags[0].span()` receiver):
            // same owner-place rule as the field projection.
            if (const auto place = resolveBorrowPath(expr);
                place.has_value() &&
                !place->rootBindingIdentity.empty()) {
                return std::vector<BorrowToken>{*place};
            }
            return candidates;
        }
        if (!typeContainsFnDeep(typeOfExpr(index))) {
            for (BorrowToken& token : *candidates) {
                token.accessPath.push_back("[]");
            }
        }
        return candidates;
    }
    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        auto candidates = borrowCandidateSet(borrow->target.get());
        // An explicit `ref` borrows the target place itself,
        // in addition to whatever the target value's closure
        // provenance names: `ref fs` over a non-capturing
        // `Vec[fn]` proved the empty capture set and guarded
        // no owner, and `ref f` over a borrow-capture closure
        // guarded only the captures, so rebinding the slot
        // under the live ref passed. The place token leads,
        // so a receiving carrier's lexical token names the
        // borrowed place. A target whose value provenance is
        // unknown (a fn parameter slot) still proves its
        // place token.
        const auto place = resolveBorrowPath(borrow->target.get());
        if (!place.has_value() ||
            place->rootBindingIdentity.empty()) {
            return candidates;
        }
        if (!candidates.has_value()) {
            return std::vector<BorrowToken>{*place};
        }
        std::vector<BorrowToken> withPlace;
        addBorrowCandidate(withPlace, *place);
        for (const BorrowToken& token : *candidates) {
            addBorrowCandidate(withPlace, token);
        }
        return withPlace;
    }
    const auto branchTail = [](const BlockStmt* block) -> Expr* {
        if (!block || block->statements.empty()) return nullptr;
        auto* stmt =
            dynamic_cast<ExprStmt*>(block->statements.back().get());
        return stmt ? stmt->expr.get() : nullptr;
    };
    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        std::vector<BorrowToken> candidates;
        for (Expr* tail : {branchTail(ifExpr->thenBlock.get()),
                           branchTail(ifExpr->elseBlock.get())}) {
            const auto branchSet = borrowCandidateSet(tail);
            if (!branchSet.has_value()) return std::nullopt;
            for (const BorrowToken& token : *branchSet) {
                addBorrowCandidate(candidates, token);
            }
        }
        return candidates;
    }
    if (auto* pick = dynamic_cast<PickExpr*>(expr)) {
        if (pick->branches.empty()) return std::nullopt;
        std::vector<BorrowToken> candidates;
        for (const auto& branch : pick->branches) {
            const auto branchSet =
                borrowCandidateSet(branchTail(branch.body.get()));
            if (!branchSet.has_value()) return std::nullopt;
            for (const BorrowToken& token : *branchSet) {
                addBorrowCandidate(candidates, token);
            }
        }
        return candidates;
    }
    if (auto* shapeInit = dynamic_cast<ShapeInitExpr*>(expr)) {
        // A view-shape literal borrows exactly the owners its
        // borrowed fields borrow: the candidate set is the
        // union over fields whose value carries a borrow.
        // Without it the receiving binding acquired no token,
        // so moving the view shape into a closure dropped the
        // guard and the owner could change under the closure
        // (the MIR stamp caught the plain binding, not the
        // capture). An owned field contributes nothing; a
        // borrowed field with unknown provenance keeps the
        // whole set unknown (conservative).
        if (!typeCarriesBorrow(typeOfExpr(shapeInit)) &&
            !typeContainsFnDeep(typeOfExpr(shapeInit))) {
            return std::nullopt;
        }
        std::vector<BorrowToken> candidates;
        for (const auto& field : shapeInit->fields) {
            if (!field.value ||
                (!typeCarriesBorrow(typeOfExpr(field.value.get())) &&
                 !typeContainsFnDeep(
                     typeOfExpr(field.value.get())))) {
                continue;
            }
            const auto fieldSet =
                borrowCandidateSet(field.value.get());
            if (!fieldSet.has_value()) {
                return std::nullopt;
            }
            for (const BorrowToken& token : *fieldSet) {
                addBorrowCandidate(candidates, token);
            }
        }
        return candidates;
    }
    if (auto* array = dynamic_cast<ArrayExpr*>(expr)) {
        if (!typeContainsFnDeep(typeOfExpr(array)) &&
            !typeCarriesBorrow(typeOfExpr(array))) {
            return std::nullopt;
        }
        std::vector<BorrowToken> candidates;
        for (const auto& element : array->elements) {
            const ResolvedType elementType =
                typeOfExpr(element.get());
            if (!typeContainsFnDeep(elementType) &&
                !typeCarriesBorrow(elementType)) {
                continue;
            }
            const auto elementSet =
                borrowCandidateSet(element.get());
            if (!elementSet.has_value()) {
                return std::nullopt;
            }
            for (const BorrowToken& token : *elementSet) {
                addBorrowCandidate(candidates, token);
            }
        }
        return candidates;
    }
    if (auto* tuple = dynamic_cast<TupleExpr*>(expr)) {
        if (!typeContainsFnDeep(typeOfExpr(tuple)) &&
            !typeCarriesBorrow(typeOfExpr(tuple))) {
            return std::nullopt;
        }
        std::vector<BorrowToken> candidates;
        for (const auto& element : tuple->elements) {
            const ResolvedType elementType =
                typeOfExpr(element.get());
            if (!typeContainsFnDeep(elementType) &&
                !typeCarriesBorrow(elementType)) {
                continue;
            }
            const auto elementSet =
                borrowCandidateSet(element.get());
            if (!elementSet.has_value()) {
                return std::nullopt;
            }
            for (const BorrowToken& token : *elementSet) {
                addBorrowCandidate(candidates, token);
            }
        }
        return candidates;
    }
    if (auto* binary = dynamic_cast<BinaryExpr*>(expr)) {
        // An operator is an implicit method call: a
        // borrow-carrying result (`a + b -> Str/Span/
        // Maybe[Span]`) proves exactly what the explicit
        // call proves -- the body-proven source operand, the
        // empty set for a proven static return, or the
        // candidate may-set of both borrow-typed operands
        // when no source is proven. Without this branch the
        // result provenance was unknown: the receiving
        // binding acquired no token, so mutating the source
        // owner under the result passed the frontend (only
        // the MIR gate's operator stamp caught it), and a
        // merge with a payload-less branch stayed rejected.
        if (!isBorrowCarrierType(typeOfExpr(binary)) &&
            !typeContainsFnDeep(typeOfExpr(binary))) {
            return std::nullopt;
        }
        const FunctionSignature* signature =
            resolveOperatorSignature(binary);
        if (!signature) {
            return std::nullopt;
        }
        if (signature->viewReturnSourceProven &&
            signature->hasViewReturnSourceSummary()) {
            // The proven may-set names exactly the source
            // operands (both, one, or none for a static
            // return): bind those owners and no other, so
            // mutating a non-source operand stays legal even
            // when the other operand's provenance is unknown
            // (an owned temporary receiver the resolved
            // implementation never returns).
            std::vector<BorrowToken> candidates;
            for (const size_t source :
                 signature->viewReturnSources()) {
                if (source >= 2) {
                    return std::nullopt;
                }
                Expr* operand = source == 0 ? binary->left.get()
                                             : binary->right.get();
                const auto inputSet = borrowCandidateSet(operand);
                if (!inputSet.has_value()) {
                    return std::nullopt;
                }
                const auto sourcePaths =
                    signature->viewReturnSourcePaths.find(source);
                const auto addConfined =
                    [&](const BorrowToken& token) {
                        if (sourcePaths ==
                            signature->viewReturnSourcePaths.end()) {
                            addBorrowCandidate(candidates, token);
                            return;
                        }
                        for (const auto& path : sourcePaths->second) {
                            BorrowToken confined = token;
                            confined.accessPath.insert(
                                confined.accessPath.end(),
                                path.begin(), path.end());
                            addBorrowCandidate(candidates,
                                               confined);
                        }
                    };
                if (inputSet->empty()) {
                    // A storage-owner operand whose fn payload
                    // proved the empty capture set: the result
                    // view borrows that place itself.
                    if (const auto place = ownerPlaceToken(operand)) {
                        addConfined(*place);
                    }
                }
                for (const BorrowToken& token : *inputSet) {
                    addConfined(token);
                }
            }
            addStaticClaimCandidates(candidates, signature);
            if (!borrowCandidatesUsable(candidates)) {
                return std::nullopt;
            }
            return candidates;
        }
        std::vector<BorrowToken> candidates;
        bool known = true;
        const auto addInput = [&](Expr* input) {
            const auto inputSet = borrowCandidateSet(input);
            if (!inputSet.has_value()) {
                known = false;
                return;
            }
            for (const BorrowToken& token : *inputSet) {
                addBorrowCandidate(candidates, token);
            }
        };
        if (signature->receiverType.has_value() &&
            isBorrowCarrierType(*signature->receiverType)) {
            addInput(binary->left.get());
        } else if (!signature->receiverType.has_value() ||
                   signature->receiverType->isUnknown()) {
            known = false;
        }
        // An owned receiver is not a candidate: the defining
        // body cannot return a borrow of it (CAT0114).
        const ResolvedType rightType = typeOfExpr(binary->right.get());
        const bool rightBorrowInput =
            (!signature->paramTypes.empty() &&
             (isBorrowCarrierType(signature->paramTypes.front()) ||
              typeContainsFnDeep(signature->paramTypes.front()))) ||
            isBorrowCarrierType(rightType) ||
            typeContainsFnDeep(rightType);
        if (rightBorrowInput) {
            addInput(binary->right.get());
        }
        if (!known || candidates.empty() ||
            !borrowCandidatesUsable(candidates)) {
            return std::nullopt;
        }
        return candidates;
    }
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (!isBorrowCarrierType(typeOfExpr(call)) &&
            !typeContainsFnDeep(typeOfExpr(call))) {
            return std::nullopt;
        }
        const FunctionSignature* signature =
            resolveCallSignature(call->callee.get());
        const auto methodSignature =
            resolveMethodSignature(call->callee.get());
        const bool foreign =
            (signature && signature->externalInfo.has_value()) ||
            (methodSignature.has_value() &&
             methodSignature->function.externalInfo.has_value());
        if (foreign) {
            // A foreign body is not safe-checked: its result
            // provenance stays unknown, as in the MIR gate.
            return std::nullopt;
        }
        if (const auto sourceInputs =
                callSourceInputExprs(call, signature, methodSignature)) {
            // Builtin or body-proven may-set: the result
            // borrows exactly the union of its source inputs'
            // candidate sets (empty for a static return), so
            // a multi-source return binds every named owner
            // and no other. An input whose own provenance is
            // unknown (a carrier fn parameter, an owned
            // temporary receiver) keeps the set unknown,
            // with the legacy single token as fallback.
            std::vector<BorrowToken> candidates;
            bool known = true;
            for (const CallSourceInput& sourceInput : *sourceInputs) {
                Expr* input = sourceInput.expr;
                const auto inputSet = borrowCandidateSet(input);
                if (!inputSet.has_value()) {
                    known = false;
                    break;
                }
                // Confine each candidate token to the paths
                // the callee equation proved for this source:
                // `grab(ref s, ...)` where the resolved
                // implementation returns `self.values.span()`
                // guards `s.values`, so `s.name` may mutate.
                const auto addConfined =
                    [&](const BorrowToken& token) {
                        if (!sourceInput.paths.has_value()) {
                            addBorrowCandidate(candidates, token);
                            return;
                        }
                        for (const auto& path :
                             *sourceInput.paths) {
                            BorrowToken confined = token;
                            confined.accessPath.insert(
                                confined.accessPath.end(),
                                path.begin(), path.end());
                            addBorrowCandidate(candidates,
                                               confined);
                        }
                    };
                if (inputSet->empty()) {
                    // A storage-owner source whose fn payload
                    // proved the empty capture set (the
                    // `fs.span()` receiver over a non-capturing
                    // `Vec[fn]`, a `Map[String, fn]` get
                    // receiver): the result view borrows that
                    // place itself, so the proven set names it
                    // instead of proving no owner.
                    if (const auto place = ownerPlaceToken(input)) {
                        addConfined(*place);
                    }
                }
                for (const BorrowToken& token : *inputSet) {
                    addConfined(token);
                }
            }
            addStaticClaimCandidates(
                candidates,
                methodSignature.has_value()
                    ? &methodSignature->function
                    : signature);
            if (known && borrowCandidatesUsable(candidates)) {
                return candidates;
            }
            if (const auto token = resolveBorrowPath(call)) {
                if (!borrowCandidatesUsable({*token})) {
                    return std::nullopt;
                }
                return std::vector<BorrowToken>{*token};
            }
            return std::nullopt;
        }
        if (methodSignature.has_value() &&
            methodSignature->isBuiltin) {
            // A builtin without an exact receiver/argument
            // source keeps unknown provenance.
            return std::nullopt;
        }
        // Unproven call: the result may borrow any
        // borrow-typed input and no owner outside that set,
        // because a safe body may only return a borrow of a
        // borrow-typed parameter/receiver or a static --
        // returning a view of an owned receiver/argument is
        // rejected in the defining body (CAT0114). This is
        // the candidate may-set the MIR gate stamps for the
        // same call, so a merge binds exactly those owners,
        // however many distinct candidates the set names.
        std::vector<BorrowToken> candidates;
        bool known = true;
        const auto addInput = [&](Expr* input) {
            const auto inputSet = borrowCandidateSet(input);
            if (!inputSet.has_value()) {
                known = false;
                return;
            }
            for (const BorrowToken& token : *inputSet) {
                addBorrowCandidate(candidates, token);
            }
        };
        if (methodSignature.has_value()) {
            if (isBorrowCarrierType(
                    methodSignature->receiverType)) {
                auto* member =
                    dynamic_cast<MemberExpr*>(call->callee.get());
                if (member) {
                    addInput(member->object.get());
                } else {
                    known = false;
                }
            } else if (methodSignature->receiverType
                           .isUnknown()) {
                known = false;
            }
            // An owned receiver is not a candidate: the
            // defining body cannot return a borrow of it.
        } else if (!signature) {
            // A closure call may also hand back a capture.
            // Only a closure binding with tagged capture
            // tokens proves that part of the set; a fn
            // parameter's captures are unknown here. A
            // literal/binding whose every return path is
            // proven to forward a static Pool claim stamps
            // that root on the result, so a second live
            // claim through the closure conflicts exactly
            // as a second direct `claim()` does; unknown
            // return provenance stamps nothing.
            auto* calleeIdent =
                dynamic_cast<IdentExpr*>(call->callee.get());
            const auto calleeSet = calleeIdent
                ? borrowCandidateSet(calleeIdent)
                : std::nullopt;
            const auto claims =
                closureReturnStaticClaims(call->callee.get());
            if (!calleeSet.has_value() && !claims.has_value()) {
                known = false;
            } else {
                if (calleeSet.has_value()) {
                    for (const BorrowToken& token : *calleeSet) {
                        addBorrowCandidate(candidates, token);
                    }
                }
                if (claims.has_value()) {
                    for (const BorrowToken& token : *claims) {
                        addBorrowCandidate(candidates, token);
                    }
                }
            }
        }
        const std::vector<ResolvedType>* paramTypes =
            signature ? &signature->paramTypes
            : methodSignature.has_value()
                ? &methodSignature->function.paramTypes
                : nullptr;
        for (size_t i = 0; i < call->args.size(); ++i) {
            Expr* arg = call->args[i].get();
            const ResolvedType argType = typeOfExpr(arg);
            const ResolvedType paramType =
                paramTypes && i < paramTypes->size()
                    ? (*paramTypes)[i]
                    : makeUnknownType();
            const bool borrowInput =
                isBorrowCarrierType(paramType) ||
                typeContainsFnDeep(paramType) ||
                isBorrowCarrierType(argType) ||
                typeContainsFnDeep(argType);
            if (borrowInput) {
                addInput(arg);
            }
        }
        addStaticClaimCandidates(
            candidates,
            methodSignature.has_value()
                ? &methodSignature->function
                : signature);
        if (!known || candidates.empty() ||
            !borrowCandidatesUsable(candidates)) {
            // No borrow-typed input at all also stays
            // unknown: the MIR gate records no provenance
            // for such a result, so claiming the empty set
            // here would diverge from build.
            return std::nullopt;
        }
        return candidates;
    }
    return std::nullopt;
}

BorrowProvenance OwnershipChecker::borrowProvenanceOf(
    Expr* expr) const {
    if (const auto cached = borrowProvenance.find(expr);
        cached != borrowProvenance.end()) {
        return cached->second;
    }
    BorrowProvenance provenance;
    provenance.isStaticBorrow = isStaticBorrowExpr(expr);
    if (const auto candidates = borrowCandidateSet(expr)) {
        provenance.candidatesKnown = true;
        provenance.candidates = *candidates;
        if (candidates->size() == 1) {
            provenance.token = candidates->front();
        } else if (candidates->empty()) {
            provenance.isStaticBorrow = true;
        }
    }
    if (!provenance.token.has_value() &&
        !provenance.isStaticBorrow) {
        // Wider or unknown may-set: keep the legacy resolved
        // token as the representative token; a receiving
        // binding acquires every proven candidate, and an
        // unknown set still cannot merge past the guard.
        provenance.token = resolveBorrowPath(expr);
    }
    return provenance;
}

bool OwnershipChecker::borrowProvenanceIsExact(Expr* expr) const {
    // Legacy exactness, kept for merges that were already
    // legal before candidate may-sets: a binding/place (even
    // a multi-candidate carrier ident, whose full set the
    // MIR gate tracks), a carrier wrapping an exact payload,
    // a builtin or body-proven call, or a branch merge of
    // exact tails. An unproven call is not exact here; it
    // merges only through the proven candidate union in the
    // merge checks.
    if (!expr) return false;
    if (isStaticBorrowExpr(expr)) return true;
    if (const auto variant = borrowCarrierVariant(expr)) {
        auto* call = dynamic_cast<CallExpr*>(expr);
        return (*variant == "Some" || *variant == "Ok") && call &&
            call->args.size() == 1 &&
            borrowProvenanceIsExact(call->args.front().get());
    }
    if (dynamic_cast<IdentExpr*>(expr)) return true;
    if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        return borrowProvenanceIsExact(member->object.get());
    }
    if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        return borrowProvenanceIsExact(index->object.get());
    }
    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        return borrowProvenanceIsExact(borrow->target.get());
    }
    const auto tailExact = [this](const BlockStmt* block) {
        if (!block || block->statements.empty()) return false;
        auto* stmt = dynamic_cast<ExprStmt*>(block->statements.back().get());
        return stmt && borrowProvenanceIsExact(stmt->expr.get());
    };
    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        return tailExact(ifExpr->thenBlock.get()) &&
            tailExact(ifExpr->elseBlock.get());
    }
    if (auto* pick = dynamic_cast<PickExpr*>(expr)) {
        return !pick->branches.empty() &&
            std::all_of(pick->branches.begin(), pick->branches.end(),
                [&](const PickBranch& branch) {
                    return tailExact(branch.body.get());
                });
    }
    if (dynamic_cast<CallExpr*>(expr)) {
        return !callResultSourceUnproven(expr);
    }
    if (dynamic_cast<BinaryExpr*>(expr)) {
        return !operatorResultSourceUnproven(expr);
    }
    return false;
}

bool OwnershipChecker::branchLocalViewEscapes(
    Expr* expr,
    const ResolvedType& viewType,
    size_t branchScopeDepth) const {
    if (!isBorrowCarrierType(viewType) || scopeStack.empty() || branchScopeDepth >= scopeStack.size()) {
        return false;
    }
    if (isStaticBorrowExpr(expr)) {
        return false;
    }

    // A view whose owner was introduced in this branch (or a
    // nested block) is invalid once the branch result is used
    // by the enclosing expression. The candidate may-set
    // names every owner an unproven call may borrow, so a
    // branch-local candidate escapes even when the legacy
    // resolved token names an outer owner.
    if (const auto candidates = borrowCandidateSet(expr)) {
        return std::any_of(
            candidates->begin(), candidates->end(),
            [&](const BorrowToken& token) {
                const auto ownerPosition =
                    findBindingPosition(token.rootBindingIdentity);
                return ownerPosition.has_value() &&
                    ownerPosition->first >= branchScopeDepth;
            });
    }
    const auto token = resolveBorrowToken(expr, viewType);
    if (!token.has_value() || token->rootBindingIdentity.empty()) {
        return false;
    }
    const auto ownerPosition = findBindingPosition(token->rootBindingIdentity);
    return ownerPosition.has_value() && ownerPosition->first >= branchScopeDepth;
}

const FunctionSignature* OwnershipChecker::resolveOperatorSignature(
    const BinaryExpr* binary) const {
    if (!binary || !semantic) {
        return nullptr;
    }
    // The signature semantic analysis recorded for this
    // expression, specialized at its instantiation: a bound
    // operator on a type parameter has no `Type.method`
    // registry entry to find afterwards, and a generic
    // implementation's exact subset lives only there.
    if (const FunctionSignature* recorded =
            semantic->lookupOperatorSignature(binary)) {
        return recorded;
    }
    std::string opMethod;
    if (binary->op == "+") opMethod = "add";
    else if (binary->op == "-") opMethod = "sub";
    else if (binary->op == "*") opMethod = "mul";
    else if (binary->op == "/") opMethod = "div";
    else if (binary->op == "==" || binary->op == "!=") opMethod = "equal";
    else if (binary->op == "<" || binary->op == ">" ||
             binary->op == "<=" || binary->op == ">=") opMethod = "compare";
    if (opMethod.empty()) {
        return nullptr;
    }
    const ResolvedType leftType = typeOfExpr(binary->left.get());
    if (leftType.isUnknown()) {
        return nullptr;
    }
    const FunctionSignature* signature =
        semantic->lookupFunctionSignature(leftType.name + "." + opMethod);
    // A same-named shape from another module must not inherit
    // this module's operator (mirrors MIR lowering).
    if (signature && !leftType.nominalIdentity.empty() &&
        signature->receiverType.has_value() &&
        !signature->receiverType->nominalIdentity.empty() &&
        leftType.nominalIdentity !=
            signature->receiverType->nominalIdentity) {
        return nullptr;
    }
    return signature;
}

bool OwnershipChecker::operatorResultSourceUnproven(Expr* source) const {
    auto* binary = dynamic_cast<BinaryExpr*>(source);
    if (!binary || !isBorrowCarrierType(typeOfExpr(binary))) {
        return false;
    }
    const FunctionSignature* signature =
        resolveOperatorSignature(binary);
    if (!signature) {
        return true;
    }
    return !(signature->viewReturnSourceProven &&
             signature->hasViewReturnSourceSummary());
}

const FunctionSignature* OwnershipChecker::resolveCallSignature(const Expr* callee) const {
    return semantic->lookupCallableSignature(callee);
}

std::optional<MethodSignature> OwnershipChecker::resolveMethodSignature(const Expr* callee) const {
    return semantic->lookupMethodSignature(callee);
}

std::optional<BorrowToken> OwnershipChecker::resolveBorrowPath(Expr* expr) const {
    if (!expr) {
        return std::nullopt;
    }
    if (const auto cached = borrowProvenance.find(expr); cached != borrowProvenance.end()) {
        return cached->second.token;
    }

    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const auto it = varStates.find(ident->name);
        if (it == varStates.end()) {
            return std::nullopt;
        }
        if (it->second.isStaticBorrow) {
            return std::nullopt;
        }
        if (it->second.lexicalBorrow.has_value()) {
            return it->second.lexicalBorrow;
        }
        if (isBorrowRootType(it->second.type)) {
            // A static Pool root keys on its identity, so a
            // direct `take()` token and a forwarded claim
            // token share one active-borrow list.
            const std::string rootName =
                it->second.bindingIdentity.rfind("static:", 0) == 0
                    ? it->second.bindingIdentity.substr(7)
                    : ident->name;
            return BorrowToken{rootName, {}, {},
                               it->second.bindingIdentity};
        }
        return std::nullopt;
    }

    if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        auto path = resolveBorrowPath(member->object.get());
        if (!path.has_value()) {
            return std::nullopt;
        }
        path->accessPath.push_back(member->member);
        return path;
    }

    if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        auto path = resolveBorrowPath(index->object.get());
        if (!path.has_value()) {
            return std::nullopt;
        }
        path->accessPath.push_back("[]");
        return path;
    }

    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        return resolveBorrowPath(borrow->target.get());
    }

    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        // A merge whose proven candidate may-set is a single
        // owner -- an exact view merged with `None`, or an
        // unproven call whose borrow-typed inputs all name
        // that owner merged with a payload-less branch --
        // binds exactly that candidate. A wider or unknown
        // set falls through to the legacy token logic below,
        // which keeps already-legal merges binding what they
        // bound before.
        if (const auto candidates = borrowCandidateSet(expr)) {
            if (candidates->size() == 1) {
                return candidates->front();
            }
            if (candidates->empty()) {
                return std::nullopt;
            }
        }
        auto tail = [](const BlockStmt* block) -> Expr* {
            if (!block || block->statements.empty()) return nullptr;
            auto* stmt = dynamic_cast<ExprStmt*>(block->statements.back().get());
            return stmt ? stmt->expr.get() : nullptr;
        };
        Expr* thenTail = tail(ifExpr->thenBlock.get());
        Expr* elseTail = tail(ifExpr->elseBlock.get());
        const auto thenToken = resolveBorrowPath(thenTail);
        const auto elseToken = resolveBorrowPath(elseTail);
        if (thenToken.has_value() && elseToken.has_value() && thenToken == elseToken) return thenToken;
        // One branch carries the view and the other provably
        // borrows no owner (`None`, `Fail(...)`, a static
        // payload): the merged carrier may borrow exactly the
        // view branch's owner, provided that branch's proven
        // candidate set collapses to that one owner (handled
        // above; this legacy path covers a resolved token
        // whose candidate set is wider or unknown).
        if (thenToken.has_value() && !elseToken.has_value() &&
            isStaticBorrowExpr(elseTail) &&
            borrowProvenanceIsExact(thenTail)) {
            return thenToken;
        }
        if (elseToken.has_value() && !thenToken.has_value() &&
            isStaticBorrowExpr(thenTail) &&
            borrowProvenanceIsExact(elseTail)) {
            return elseToken;
        }
        return std::nullopt;
    }
    if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
        if (const auto candidates = borrowCandidateSet(expr)) {
            if (candidates->size() == 1) {
                return candidates->front();
            }
            if (candidates->empty()) {
                return std::nullopt;
            }
        }
        std::optional<BorrowToken> common;
        bool sawPayloadLess = false;
        bool tokenBranchesExact = true;
        for (const auto& branch : pickExpr->branches) {
            if (!branch.body || branch.body->statements.empty()) return std::nullopt;
            auto* stmt = dynamic_cast<ExprStmt*>(branch.body->statements.back().get());
            if (!stmt) return std::nullopt;
            const auto token = resolveBorrowPath(stmt->expr.get());
            if (!token.has_value()) {
                // A payload-less branch (`None`, `Fail(...)`, a
                // static payload) adds no owner to the merge;
                // an unknown-provenance branch still does.
                if (!isStaticBorrowExpr(stmt->expr.get())) {
                    return std::nullopt;
                }
                sawPayloadLess = true;
                continue;
            }
            tokenBranchesExact = tokenBranchesExact &&
                borrowProvenanceIsExact(stmt->expr.get());
            if (!common.has_value()) common = token;
            else if (*common != *token) return std::nullopt;
        }
        if (sawPayloadLess && !tokenBranchesExact) return std::nullopt;
        return common;
    }
    if (dynamic_cast<BinaryExpr*>(expr)) {
        // Operator result: the proven candidate set collapses
        // to the single resolved token when it names one
        // owner; a wider set is guarded by the candidate
        // token path, and a proven static result has none.
        if (const auto candidates = borrowCandidateSet(expr)) {
            if (candidates->size() == 1) {
                return candidates->front();
            }
            return std::nullopt;
        }
        return std::nullopt;
    }
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (semantic != nullptr) {
            const auto constructorIt = semantic->result().choiceConstructors.find(call);
            if (constructorIt != semantic->result().choiceConstructors.end() &&
                (isBorrowedStrMaybeType(constructorIt->second.resultType) ||
                 isBorrowedSpanMaybeType(constructorIt->second.resultType) ||
                 isBorrowedArenaResultType(constructorIt->second.resultType)) &&
                (constructorIt->second.variantName == "Some" ||
                 constructorIt->second.variantName == "Ok") &&
                call->args.size() == 1) {
                return resolveBorrowPath(call->args.front().get());
            }
        }
        const FunctionSignature* signature = resolveCallSignature(call->callee.get());
        const auto methodSignature = resolveMethodSignature(call->callee.get());
        // A representative token exists only when the exact
        // may-set names one input; a multi-source result has
        // no single root and its candidate set (above) is
        // the guard. A conservative summary likewise has no
        // representative: naming its first candidate would
        // let a binding guard only that owner.
        if (const auto sourceInputs =
                callSourceInputExprs(call, signature, methodSignature)) {
            if (sourceInputs->size() == 1) {
                auto token =
                    resolveBorrowPath(sourceInputs->front().expr);
                if (token.has_value() &&
                    sourceInputs->front().paths.has_value()) {
                    if (sourceInputs->front().paths->size() != 1) {
                        return std::nullopt;
                    }
                    const auto& path =
                        *sourceInputs->front().paths->begin();
                    token->accessPath.insert(
                        token->accessPath.end(), path.begin(),
                        path.end());
                }
                return token;
            }
            if (sourceInputs->empty()) {
                // A proven static return with one exclusive
                // claim (`claim() -> ref Pool`) has exactly
                // that claim as its representative token.
                if (const auto candidates =
                        borrowCandidateSet(call);
                    candidates.has_value() &&
                    candidates->size() == 1 &&
                    candidates->front()
                            .rootBindingIdentity.rfind(
                                "static:", 0) == 0) {
                    return candidates->front();
                }
            }
            return std::nullopt;
        }
        return std::nullopt;
    }

    return std::nullopt;
}

std::optional<std::string> OwnershipChecker::resolveBorrowRootName(Expr* expr) const {
    const auto path = resolveBorrowPath(expr);
    if (!path.has_value()) {
        return std::nullopt;
    }
    return path->rootName;
}

std::optional<OwnershipChecker::ReborrowSource> OwnershipChecker::resolveSpanReborrowSource(
    Expr* expr) const {
    if (!expr) {
        return std::nullopt;
    }
    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        return resolveSpanReborrowSource(borrow->target.get());
    }
    if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        return resolveSpanReborrowSource(member->object.get());
    }
    if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        return resolveSpanReborrowSource(index->object.get());
    }
    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        const auto methodSignature = resolveMethodSignature(call->callee.get());
        if (methodSignature.has_value() && methodSignature->isBuiltin &&
            (methodSignature->name == "span" ||
             methodSignature->name == "try_span")) {
            if (auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
                return resolveSpanReborrowSource(member->object.get());
            }
        }
        return std::nullopt;
    }
    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const auto it = varStates.find(ident->name);
        if (it == varStates.end()) {
            return std::nullopt;
        }
        if (it->second.lexicalBorrow.has_value()) {
            const BorrowToken& lexical = *it->second.lexicalBorrow;
            ReborrowSource source;
            source.viewKind = lexical.viewKind;
            source.ancestorIds.push_back(lexical.borrowId);
            source.ancestorIds.insert(
                source.ancestorIds.end(),
                lexical.reborrowAncestorIds.begin(), lexical.reborrowAncestorIds.end());
            source.hasLexicalChain = true;
            return source;
        }
        // Parameter carriers have no lexical token on the root; the kind
        // comes from the declared type and there is no ancestor to exempt.
        ReborrowSource source;
        source.viewKind = it->second.type.isView() ? it->second.type.viewKind : "ref";
        return source;
    }
    return std::nullopt;
}

std::optional<BorrowToken> OwnershipChecker::resolveBorrowToken(
    Expr* expr, const ResolvedType& viewType, bool spanReceiver,
    bool preserveSpanBorrowKind) const {
    if (!typeCarriesBorrow(viewType)) {
        return std::nullopt;
    }

    auto token = resolveBorrowPath(expr);
    if (!token.has_value()) {
        return std::nullopt;
    }

    // The source carrier's own kind/identity, before the new token
    // below resets them: a binding copy of a proven mutable Span
    // reborrows nested under the source token it replaces.
    const std::string sourceViewKind = token->viewKind;
    const size_t sourceBorrowId = token->borrowId;
    const std::vector<size_t> sourceAncestorIds = token->reborrowAncestorIds;

    token->viewKind = viewType.isView() ? viewType.viewKind
        : (isBorrowedArenaResultType(viewType) ||
           isBorrowedStrMaybeType(viewType))
            // The carrier kind is its payload kind:
            // Result[ref mut T, ArenaError] (try_get_mut) and
            // Maybe[ref mut V] (Map.get_mut, 2026-12-26) hold
            // the exclusive borrow of the owner, Maybe[ref V]
            // (Map.get) and Maybe[Span[T]] the shared one.
            ? (viewType.params.front().viewKind == "ref mut"
                   ? "ref mut"
                   : "ref")
            : "ref";
    // A static Pool claim stays exclusive even when the
    // receiving view is the downgraded shared `ref`.
    if (token->rootBindingIdentity.rfind("static:", 0) == 0 &&
        sourceViewKind == "ref mut") {
        token->viewKind = "ref mut";
    }
    if (auto* borrowExpr = dynamic_cast<BorrowExpr*>(expr)) {
        token->viewKind = borrowExpr->isMutable ? "ref mut" : "ref";
    }
    // A resolved token is a new borrow, never the carrier's own token;
    // lexical bindings assign a fresh borrowId before acquiring.
    token->borrowId = 0;
    token->reborrowAncestorIds.clear();

    if (isBorrowedSpanMaybeType(viewType)) {
        // try_span reborrows like span: the Maybe carrier inherits
        // the receiver carrier's kind, so a writable Span can only
        // come out of an exclusive receiver borrow.
        if (auto* call = dynamic_cast<CallExpr*>(expr)) {
            const auto methodSignature = resolveMethodSignature(call->callee.get());
            if (methodSignature.has_value() && methodSignature->isBuiltin &&
                methodSignature->name == "try_span") {
                if (const auto source = resolveSpanReborrowSource(expr)) {
                    token->viewKind = source->viewKind == "ref mut" ? "ref mut" : "ref";
                    token->reborrowAncestorIds = source->ancestorIds;
                }
            }
        }
    } else if ((viewType.name == "Span" && !viewType.isView()) ||
        isBorrowedStrMaybeType(viewType)) {
        // A direct builtin `span()` call reborrows: the Span inherits
        // the receiver carrier's kind, so a Span from `ref mut` is the
        // unique mutable view and a Span from a shared `ref` stays shared.
        // A binding copy of an existing Span moves the source binding,
        // so it keeps the source kind the same way, nested under the
        // source token. A plain `Span[T]` parameter has no proven kind
        // (its token kind is empty/shared), so copying it into a `var`
        // stays read-only instead of laundering a shared borrow.
        if (auto* call = dynamic_cast<CallExpr*>(expr)) {
            const auto methodSignature = resolveMethodSignature(call->callee.get());
            if (methodSignature.has_value() && methodSignature->isBuiltin &&
                (methodSignature->name == "span" ||
                 methodSignature->name == "try_span")) {
                if (const auto source = resolveSpanReborrowSource(expr)) {
                    token->viewKind = source->viewKind == "ref mut" ? "ref mut" : "ref";
                    token->reborrowAncestorIds = source->ancestorIds;
                }
            }
            // A Span returned from a call does not preserve the kind:
            // the plain Span return type carries no mutable proof,
            // exactly like a plain Span parameter, and the argument
            // binding was not moved by the call.
        } else if (preserveSpanBorrowKind && viewType.name == "Span" &&
                   sourceViewKind == "ref mut") {
            token->viewKind = "ref mut";
            if (sourceBorrowId != 0) {
                token->reborrowAncestorIds.push_back(sourceBorrowId);
            }
            token->reborrowAncestorIds.insert(
                token->reborrowAncestorIds.end(),
                sourceAncestorIds.begin(), sourceAncestorIds.end());
        }
    } else if (viewType.name == "Span" && viewType.isView()) {
        // `ref mut Span` may only be created from a Span that is itself
        // the unique mutable view; upgrading a shared Span stays a plain
        // conflicting borrow and is rejected as before.
        if (const auto source = resolveSpanReborrowSource(expr);
            source.has_value() && source->hasLexicalChain &&
            !(token->viewKind == "ref mut" && source->viewKind != "ref mut")) {
            token->reborrowAncestorIds = source->ancestorIds;
        }
    } else if (spanReceiver) {
        if (const auto source = resolveSpanReborrowSource(expr)) {
            token->reborrowAncestorIds = source->ancestorIds;
        }
    } else if (sourceBorrowId != 0 &&
               !(token->viewKind == "ref mut" && sourceViewKind != "ref mut")) {
        // Reborrowing a local carrier (`write(ref mut m)`,
        // `read(ref m)`, `ref mut node.value` from an arena
        // `get_mut` carrier, the `Result[ref T]` of `try_get`
        // through a static `take()` handle) is nested under the
        // carrier's own borrow, the same pattern as a Span from
        // `ref mut`: the
        // carrier and its ancestors are suspended, not conflicting,
        // while every other active borrow (a sibling reborrow, a
        // direct borrow of the owner) still conflicts. A direct
        // owner borrow has no source borrow id and gets no
        // exemption, and a shared carrier can never be upgraded
        // to `ref mut` through this path. Parameter carriers have
        // no lexical token, so they never needed the exemption.
        token->reborrowAncestorIds.push_back(sourceBorrowId);
        token->reborrowAncestorIds.insert(
            token->reborrowAncestorIds.end(),
            sourceAncestorIds.begin(), sourceAncestorIds.end());
    }

    return token;
}

bool OwnershipChecker::acquireBorrowToken(const BorrowToken& token, const AstNode* node) {
    if (token.rootBindingIdentity.empty()) {
        reportError(
            node,
            "Cannot safely track the owner of this borrowed view. Hint: bind the owner to a local variable before creating the view.");
        return false;
    }
    const auto it = varStates.find(token.rootName);
    if (it == varStates.end() || !isBorrowRootType(it->second.type) ||
        it->second.bindingIdentity != token.rootBindingIdentity) {
        return false;
    }

    auto& state = it->second;
    if (!isDefinitelyInitialized(state.storageState)) {
        return false;
    }

    for (const auto& active : state.activeBorrows) {
        // A reborrow is nested under its exact ancestor borrows (Span from
        // `ref mut`, `ref mut Span` from that Span); those ancestors are
        // suspended, not conflicting. Every other active borrow conflicts
        // exactly as before.
        if (active.borrowId != 0 &&
            std::find(token.reborrowAncestorIds.begin(), token.reborrowAncestorIds.end(),
                      active.borrowId) != token.reborrowAncestorIds.end()) {
            continue;
        }
        // A mutation inside a branch a literal condition
        // proves dead never runs, so it cannot invalidate
        // a reserved destination address held across the
        // value: only that reservation conflict is
        // suppressed, every other conflict still reports.
        if (deadBranchDepth > 0 && active.reservedPlace &&
            !token.reservedPlace) {
            continue;
        }
        if (borrowTokensConflict(active, token)) {
            reportError(node, borrowConflictMessage(token, active));
            return false;
        }
    }

    auto activeToken = token;
    if (!activeToken.originSpan.isValid() && node) {
        activeToken.originSpan = node->span;
    }
    state.activeBorrows.push_back(std::move(activeToken));
    return true;
}

void OwnershipChecker::releaseBorrowToken(const BorrowToken& token) {
    const auto it = varStates.find(token.rootName);
    if (token.rootBindingIdentity.empty() || it == varStates.end() || !isBorrowRootType(it->second.type) ||
        it->second.bindingIdentity != token.rootBindingIdentity) {
        return;
    }

    auto& borrows = it->second.activeBorrows;
    // A lexical token releases exactly itself, by id: token
    // equality ignores borrowId/carrierBindingKey (branch joins
    // recognize the same borrow across paths), so an equality
    // match can remove a different token at the same place --
    // the capture-guard clone a stored closure adopted, which
    // sits after the pick token in the list and was removed
    // by the pick binding's scope exit, leaving the stored
    // closure unguarded while its owner changed. A transient
    // token (id 0) has no identity of its own and still
    // releases by equality, newest first.
    const auto match = token.borrowId != 0
        ? std::find_if(
              borrows.rbegin(), borrows.rend(),
              [&](const BorrowToken& active) {
                  return active.borrowId == token.borrowId;
              })
        : std::find(borrows.rbegin(), borrows.rend(), token);
    if (match != borrows.rend()) {
        borrows.erase(std::prev(match.base()));
    }
}

void OwnershipChecker::releaseLexicalBorrow(TrackedVar& state) {
    if (state.lexicalBorrow.has_value()) {
        releaseBorrowToken(*state.lexicalBorrow);
        state.lexicalBorrow.reset();
    }
}

void OwnershipChecker::checkWriteThroughCarrier(const AstNode* node, const TrackedVar& state) {
    if (!state.lexicalBorrow.has_value()) {
        // A parameter carrier has no lexical token on a root; borrows
        // of the parameter itself are tracked on its own state and
        // already reported by the assignment check.
        return;
    }
    const BorrowToken& own = *state.lexicalBorrow;
    const auto rootIt = varStates.find(own.rootName);
    if (rootIt == varStates.end() ||
        rootIt->second.bindingIdentity != own.rootBindingIdentity) {
        return;
    }
    BorrowToken mutationTarget = own;
    mutationTarget.viewKind = "ref mut";
    for (const auto& active : rootIt->second.activeBorrows) {
        const bool authorized =
            (own.borrowId != 0 &&
             (active.borrowId == own.borrowId ||
              std::find(own.reborrowAncestorIds.begin(),
                        own.reborrowAncestorIds.end(),
                        active.borrowId) != own.reborrowAncestorIds.end())) ||
            (own.borrowId == 0 && active == own);
        if (authorized) {
            continue;
        }
        if (borrowTokensConflict(active, mutationTarget)) {
            reportError(
                node,
                pathConflictMessage(formatBorrowTarget(mutationTarget), active));
            break;
        }
    }
}

// Borrow-capture closure carriers: a closure that captures by
// borrow holds one shared borrow token per capture on the
// captured owner. Tagging those tokens with the closure
// binding's key makes the binding a borrow carrier like a
// `ref`/`Span` binding, so the dataflow last-use release ends
// the capture borrow at the closure's last use instead of the
// lexical scope end. The walker guards the release with the
// escaping-use set, so a closure that is stored, returned, or
// captured keeps its capture borrow lexical.
void OwnershipChecker::tagPendingClosureCaptures(
    const std::string& carrierKey, size_t frameDepth) {
    if (carrierKey.empty()) {
        return;
    }
    std::unordered_set<size_t> borrowIds;
    for (size_t frame = frameDepth;
         frame < pendingClosureCaptureFrames.size(); ++frame) {
        for (const size_t borrowId : pendingClosureCaptureFrames[frame].borrowIds) {
            borrowIds.insert(borrowId);
        }
    }
    if (borrowIds.empty()) {
        return;
    }
    for (auto& [ownerName, ownerState] : varStates) {
        (void)ownerName;
        for (BorrowToken& active : ownerState.activeBorrows) {
            if (borrowIds.count(active.borrowId)) {
                active.carrierBindingKey = carrierKey;
            }
        }
    }
    for (auto& [orphan, ownerDepth] : orphanedCaptureTokens) {
        (void)ownerDepth;
        if (borrowIds.count(orphan.borrowId)) {
            orphan.carrierBindingKey = carrierKey;
        }
    }
}

void OwnershipChecker::duplicateClosureCaptureTokens(
    const Expr* source, const std::string& carrierKey) {
    if (!source || carrierKey.empty()) {
        return;
    }
    // Every closure binding mentioned in the source expression
    // may be the value the new binding holds (a plain copy, a
    // call that returns its closure argument, a branch that
    // yields it), so the new binding adopts a clone of each
    // one's capture tokens and guards the owners until its own
    // last use.
    std::unordered_set<std::string> sourceKeys;
    const std::function<void(const Expr*)> collect =
        [&](const Expr* node) {
            if (!node) {
                return;
            }
            if (const auto* ident = dynamic_cast<const IdentExpr*>(node)) {
                if (!ident->backendBindingKey.empty() &&
                    ident->backendBindingKey != carrierKey &&
                    typeContainsFnDeep(typeOfExpr(node))) {
                    sourceKeys.insert(ident->backendBindingKey);
                }
                return;
            }
            if (const auto* call = dynamic_cast<const CallExpr*>(node)) {
                collect(call->callee.get());
                for (const auto& arg : call->args) {
                    collect(arg.get());
                }
            } else if (const auto* member =
                           dynamic_cast<const MemberExpr*>(node)) {
                collect(member->object.get());
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(node)) {
                collect(index->object.get());
                collect(index->index.get());
            } else if (const auto* tuple =
                           dynamic_cast<const TupleExpr*>(node)) {
                for (const auto& element : tuple->elements) {
                    collect(element.get());
                }
            } else if (const auto* array =
                           dynamic_cast<const ArrayExpr*>(node)) {
                for (const auto& element : array->elements) {
                    collect(element.get());
                }
            } else if (const auto* shape =
                           dynamic_cast<const ShapeInitExpr*>(node)) {
                for (const auto& field : shape->fields) {
                    collect(field.value.get());
                }
            } else if (const auto* binary =
                           dynamic_cast<const BinaryExpr*>(node)) {
                collect(binary->left.get());
                collect(binary->right.get());
            } else if (const auto* unary =
                           dynamic_cast<const UnaryExpr*>(node)) {
                collect(unary->operand.get());
            } else if (const auto* borrow =
                           dynamic_cast<const BorrowExpr*>(node)) {
                collect(borrow->target.get());
            } else if (const auto* ifExpr =
                           dynamic_cast<const IfExpr*>(node)) {
                collect(ifExpr->condition.get());
                for (const BlockStmt* block :
                     {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
                    if (!block) {
                        continue;
                    }
                    for (const auto& statement : block->statements) {
                        if (const auto* exprStmt =
                                dynamic_cast<const ExprStmt*>(statement.get())) {
                            collect(exprStmt->expr.get());
                        }
                    }
                }
            } else if (const auto* pick =
                           dynamic_cast<const PickExpr*>(node)) {
                collect(pick->value.get());
                for (const PickBranch& branch : pick->branches) {
                    if (!branch.body) {
                        continue;
                    }
                    for (const auto& statement : branch.body->statements) {
                        if (const auto* exprStmt =
                                dynamic_cast<const ExprStmt*>(statement.get())) {
                            collect(exprStmt->expr.get());
                        }
                    }
                }
            }
            // A closure literal's body mentions are captures of
            // the new closure, not the value being copied; its
            // own capture tokens arrive through the pending
            // frames instead.
        };
    collect(source);
    if (sourceKeys.empty()) {
        return;
    }
    // The source carrier's own lexical token is not a capture
    // guard: cloning it onto the adopting binding duplicates
    // the exclusive borrow itself (`var view = r.span()` over
    // `r: ref mut Vec[fn]` cloned r's `ref mut fs` token onto
    // `view`, where it conflicted with the Span token derived
    // from that same borrow -- writable Span[fn] could not be
    // created at all, while Span[String] never adopted). The
    // adopting carrier acquires its own token for the value it
    // holds; only the capture guards tagged with the source
    // carrier clone across.
    std::unordered_set<size_t> lexicalTokenIds;
    // A view carrier (`r: ref mut Vec[fn]`, a writable
    // `Span[fn]`) also carries a tagged copy of its own
    // authorizing borrow at the same place and kind as its
    // lexical token, under a different id. Cloning that copy
    // onto the adopting binding (`var view = r.span()`,
    // `var view2 = view`) duplicates the exclusive borrow and
    // the store through the new view then conflicts with the
    // clone, which no exemption names. The adopting carrier
    // acquires its own authorizing token; only capture guards
    // (shared clones on ultimate owners) travel. A closure
    // binding is not a view: its lexical token may be the
    // only guard (direct owner capture), so it still clones.
    std::unordered_set<std::string> viewAuthorizingPlaces;
    for (const auto& [name, state] : varStates) {
        (void)name;
        if (sourceKeys.count(state.backendBindingKey) &&
            state.lexicalBorrow.has_value() &&
            state.lexicalBorrow->borrowId != 0) {
            lexicalTokenIds.insert(state.lexicalBorrow->borrowId);
            if (state.type.isView()) {
                std::string place =
                    state.lexicalBorrow->rootBindingIdentity + "|" +
                    state.lexicalBorrow->viewKind;
                for (const std::string& step :
                     state.lexicalBorrow->accessPath) {
                    place += "/" + step;
                }
                viewAuthorizingPlaces.insert(place);
            }
        }
    }
    const auto isViewAuthorizingToken = [&](const BorrowToken& active) {
        std::string place =
            active.rootBindingIdentity + "|" + active.viewKind;
        for (const std::string& step : active.accessPath) {
            place += "/" + step;
        }
        return viewAuthorizingPlaces.count(place) != 0;
    };
    for (auto& [ownerName, ownerState] : varStates) {
        (void)ownerName;
        std::vector<BorrowToken> clones;
        for (const BorrowToken& active : ownerState.activeBorrows) {
            if (sourceKeys.count(active.carrierBindingKey) &&
                !lexicalTokenIds.count(active.borrowId) &&
                !isViewAuthorizingToken(active)) {
                BorrowToken clone = active;
                clone.borrowId = nextBorrowId++;
                clone.carrierBindingKey = carrierKey;
                if (std::find(clone.reborrowAncestorIds.begin(),
                              clone.reborrowAncestorIds.end(),
                              active.borrowId) ==
                    clone.reborrowAncestorIds.end()) {
                    clone.reborrowAncestorIds.push_back(active.borrowId);
                }
                clones.push_back(clone);
            }
        }
        for (BorrowToken& clone : clones) {
            ownerState.activeBorrows.push_back(std::move(clone));
        }
    }
    // Orphaned guards (a move-capture carrier parameter with
    // no source token to clone) travel with a copy exactly
    // like active tokens: copying the closure into a binding
    // that then returns or stores it must not launder the
    // escape the original binding would have reported.
    {
        std::vector<std::pair<BorrowToken, size_t>> clones;
        for (const auto& [orphan, ownerDepth] :
             orphanedCaptureTokens) {
            if (sourceKeys.count(orphan.carrierBindingKey) &&
                !lexicalTokenIds.count(orphan.borrowId) &&
                !isViewAuthorizingToken(orphan)) {
                BorrowToken clone = orphan;
                clone.borrowId = nextBorrowId++;
                clone.carrierBindingKey = carrierKey;
                if (std::find(clone.reborrowAncestorIds.begin(),
                              clone.reborrowAncestorIds.end(),
                              orphan.borrowId) ==
                    clone.reborrowAncestorIds.end()) {
                    clone.reborrowAncestorIds.push_back(
                        orphan.borrowId);
                }
                clones.emplace_back(std::move(clone), ownerDepth);
            }
        }
        for (auto& clone : clones) {
            orphanedCaptureTokens.push_back(std::move(clone));
        }
    }
}

void OwnershipChecker::adoptClosureValue(
    const Expr* source, const std::string& carrierKey,
    size_t frameDepth, const std::string& carrierName) {
    // The nested claim summary travels with the value
    // into this binding (and its field places), so a
    // later call through any of them stamps the root.
    recordClaimSummary(carrierKey, carrierName,
                       claimSummaryOf(source));
    // A view carrier source (`r.span()` over a `Vec[fn]`, a
    // `ref Vec[fn]`) is guarded by its own borrow token,
    // acquired by the carrier binding path; cloning the
    // receiver's tokens onto it as closure captures would
    // make the span conflict with the very borrow it
    // reborrows.
    if (source) {
        const ResolvedType sourceType = typeOfExpr(source);
        if (sourceType.name == "Span" ||
            sourceType.name == "Str" ||
            !sourceType.viewKind.empty()) {
            return;
        }
    }
    if (!carrierKey.empty()) {
        // Record the static Pool claims this binding's call
        // results are proven to carry, or poison the key
        // when the incoming closure's return provenance is
        // unknown: a later call must never stamp a guessed
        // root. Proven sets union across paths (the binding
        // may hold either closure), unknown never downgrades.
        const auto claims = closureReturnStaticClaims(source);
        if (!claims.has_value()) {
            closureReturnClaimUnknownKeys.insert(carrierKey);
            closureReturnClaimsByKey.erase(carrierKey);
        } else if (!closureReturnClaimUnknownKeys.contains(
                       carrierKey)) {
            auto& recorded = closureReturnClaimsByKey[carrierKey];
            for (const BorrowToken& token : *claims) {
                bool present = false;
                for (const BorrowToken& existing : recorded) {
                    present = present ||
                        existing.rootBindingIdentity ==
                            token.rootBindingIdentity;
                }
                if (!present) {
                    recorded.push_back(token);
                }
            }
        }
        const ClosureEnvKnowledge incoming =
            closureEnvKnowledgeOf(source);
        const auto existing =
            closureEnvKnowledgeByKey.find(carrierKey);
        if (existing == closureEnvKnowledgeByKey.end()) {
            closureEnvKnowledgeByKey[carrierKey] = incoming;
        } else if (existing->second ==
                       ClosureEnvKnowledge::ProvenNoEnv &&
                   incoming != ClosureEnvKnowledge::ProvenNoEnv) {
            existing->second = incoming;
        }
        // ProvenEnvMay/Unknown never downgrade: another path
        // may still hold the owned environment.
    }
    // Clone first, remembering which token ids are the clones,
    // then kill every older token tagged with this carrier.
    std::unordered_set<size_t> before;
    for (const auto& [ownerName, ownerState] : varStates) {
        (void)ownerName;
        for (const BorrowToken& active : ownerState.activeBorrows) {
            if (active.carrierBindingKey == carrierKey) {
                before.insert(active.borrowId);
            }
        }
    }
    for (const auto& [orphan, ownerDepth] :
         orphanedCaptureTokens) {
        (void)ownerDepth;
        if (orphan.carrierBindingKey == carrierKey) {
            before.insert(orphan.borrowId);
        }
    }
    duplicateClosureCaptureTokens(source, carrierKey);
    const bool selfSource = [&] {
        // `f = stash(f)`: the value may be the carrier's own
        // closure, whose captures must stay guarded.
        bool found = false;
        const std::function<void(const Expr*)> scan =
            [&](const Expr* node) {
                if (!node || found) {
                    return;
                }
                if (const auto* ident =
                        dynamic_cast<const IdentExpr*>(node)) {
                    found = ident->backendBindingKey == carrierKey;
                    return;
                }
                if (const auto* call = dynamic_cast<const CallExpr*>(node)) {
                    scan(call->callee.get());
                    for (const auto& arg : call->args) {
                        scan(arg.get());
                    }
                } else if (const auto* member =
                               dynamic_cast<const MemberExpr*>(node)) {
                    scan(member->object.get());
                } else if (const auto* index =
                               dynamic_cast<const IndexExpr*>(node)) {
                    scan(index->object.get());
                    scan(index->index.get());
                } else if (const auto* tuple =
                               dynamic_cast<const TupleExpr*>(node)) {
                    for (const auto& element : tuple->elements) {
                        scan(element.get());
                    }
                } else if (const auto* array =
                               dynamic_cast<const ArrayExpr*>(node)) {
                    for (const auto& element : array->elements) {
                        scan(element.get());
                    }
                }
            };
        scan(source);
        return found;
    }();
    if (!selfSource) {
        std::vector<BorrowToken> ending;
        for (const auto& [ownerName, ownerState] : varStates) {
            (void)ownerName;
            for (const BorrowToken& active : ownerState.activeBorrows) {
                if (active.carrierBindingKey == carrierKey &&
                    before.count(active.borrowId)) {
                    ending.push_back(active);
                }
            }
        }
        for (const auto& [orphan, ownerDepth] :
             orphanedCaptureTokens) {
            (void)ownerDepth;
            if (orphan.carrierBindingKey == carrierKey &&
                before.count(orphan.borrowId)) {
                ending.push_back(orphan);
            }
        }
        noteCaptureTokensEnded(ending);
        for (auto& [ownerName, ownerState] : varStates) {
            (void)ownerName;
            auto& borrows = ownerState.activeBorrows;
            borrows.erase(
                std::remove_if(
                    borrows.begin(), borrows.end(),
                    [&](const BorrowToken& active) {
                        return active.carrierBindingKey == carrierKey &&
                               before.count(active.borrowId);
                    }),
                borrows.end());
        }
        orphanedCaptureTokens.erase(
            std::remove_if(
                orphanedCaptureTokens.begin(),
                orphanedCaptureTokens.end(),
                [&](const std::pair<BorrowToken, size_t>& orphan) {
                    return orphan.first.carrierBindingKey ==
                               carrierKey &&
                           before.count(orphan.first.borrowId);
                }),
            orphanedCaptureTokens.end());
    }
    if (source && !carrierKey.empty() &&
        !dynamic_cast<const IdentExpr*>(source) &&
        typeContainsFnDeep(typeOfExpr(source))) {
        // A value produced by a call/projection/aggregate
        // carries implicit provenance from its source
        // inputs: acquire exactly the proven candidate
        // owners, tagged with this carrier, so mutating,
        // moving, or dropping a source while the carrier
        // lives conflicts and last use releases it.
        acquireCarrierCandidateTokens(
            const_cast<Expr*>(source), typeOfExpr(source),
            carrierKey, source, 0, false);
    }
    tagPendingClosureCaptures(carrierKey, frameDepth);
}

void OwnershipChecker::noteCaptureTokensEnded(
    const std::vector<BorrowToken>& tokens) {
    for (const BorrowToken& token : tokens) {
        for (const size_t ancestor : token.reborrowAncestorIds) {
            endedCaptureSourceIds.insert(ancestor);
        }
    }
}

void OwnershipChecker::releaseTransientBorrowCaptures(
    size_t frameDepth) {
    std::unordered_set<size_t> borrowIds;
    for (size_t frame = frameDepth;
         frame < pendingClosureCaptureFrames.size(); ++frame) {
        // A move-capture carrier closure consumed by this
        // call drops its environment here exactly like a
        // borrow closure: the caller (finishTransient) has
        // already proven the callee cannot keep it and the
        // result carries no borrow/Fn, so its guard ends.
        for (const size_t borrowId :
             pendingClosureCaptureFrames[frame].borrowIds) {
            borrowIds.insert(borrowId);
        }
    }
    if (borrowIds.empty()) {
        return;
    }
    // A token a binding/container already adopted (tagged
    // with its carrier key) is not transient: the adopting
    // carrier may call the closure after this call, so only
    // still-untagged capture tokens end here.
    std::vector<BorrowToken> ending;
    for (const auto& [ownerName, ownerState] : varStates) {
        (void)ownerName;
        for (const BorrowToken& active : ownerState.activeBorrows) {
            if (borrowIds.count(active.borrowId) &&
                active.carrierBindingKey.empty()) {
                ending.push_back(active);
            }
        }
    }
    for (const auto& [orphan, ownerDepth] :
         orphanedCaptureTokens) {
        (void)ownerDepth;
        if (borrowIds.count(orphan.borrowId) &&
            orphan.carrierBindingKey.empty()) {
            ending.push_back(orphan);
        }
    }
    noteCaptureTokensEnded(ending);
    std::unordered_set<size_t> endingIds;
    for (const BorrowToken& token : ending) {
        endingIds.insert(token.borrowId);
    }
    for (auto& [ownerName, ownerState] : varStates) {
        (void)ownerName;
        auto& borrows = ownerState.activeBorrows;
        borrows.erase(
            std::remove_if(
                borrows.begin(), borrows.end(),
                [&](const BorrowToken& active) {
                    return endingIds.count(active.borrowId) != 0;
                }),
            borrows.end());
    }
    orphanedCaptureTokens.erase(
        std::remove_if(
            orphanedCaptureTokens.begin(), orphanedCaptureTokens.end(),
            [&](const std::pair<BorrowToken, size_t>& orphan) {
                return endingIds.count(orphan.first.borrowId) != 0;
            }),
        orphanedCaptureTokens.end());
}

void OwnershipChecker::releaseClosureCaptureTokens(
    const std::string& carrierKey) {
    if (carrierKey.empty()) {
        return;
    }
    {
        std::vector<BorrowToken> ending;
        for (const auto& [ownerName, ownerState] : varStates) {
            (void)ownerName;
            for (const BorrowToken& active : ownerState.activeBorrows) {
                if (active.carrierBindingKey == carrierKey) {
                    ending.push_back(active);
                }
            }
        }
        for (const auto& [orphan, ownerDepth] :
             orphanedCaptureTokens) {
            (void)ownerDepth;
            if (orphan.carrierBindingKey == carrierKey) {
                ending.push_back(orphan);
            }
        }
        noteCaptureTokensEnded(ending);
    }
    for (auto& [ownerName, ownerState] : varStates) {
        (void)ownerName;
        auto& borrows = ownerState.activeBorrows;
        borrows.erase(
            std::remove_if(borrows.begin(), borrows.end(),
                           [&](const BorrowToken& active) {
                               return active.carrierBindingKey == carrierKey;
                           }),
            borrows.end());
    }
    orphanedCaptureTokens.erase(
        std::remove_if(
            orphanedCaptureTokens.begin(), orphanedCaptureTokens.end(),
            [&](const std::pair<BorrowToken, size_t>& orphan) {
                return orphan.first.carrierBindingKey == carrierKey;
            }),
        orphanedCaptureTokens.end());
}

bool OwnershipChecker::typeContainsFnDeep(const ResolvedType& type) const {
    // Shallowest depth each distinct type was explored at. The
    // visited check must run before the parameter walk: a nested
    // generic (`Wrap[Wrap[...]]`, `Pair[Pair[...]]`) reaches the
    // same subterm through both its type argument and the
    // substituted field, so checking after the parameters
    // re-walked the whole subtree per level (2^depth). A revisit
    // at a greater or equal depth has no more expansion budget
    // than the first exploration, so it contributes nothing; a
    // shallower revisit re-explores with its larger budget.
    std::unordered_map<std::string, int> visiting;
    // Growing generic recursion (`choice C[T] { node(Vec[C[Vec[T]]]) }`)
    // unfolds to a new instantiation at every level, so the visited
    // set alone never closes it. Bound nominal expansion depth like
    // the payload validators do; an `fn` fixed in the definition is
    // seen in the first expansions, and one arriving through a type
    // argument is seen by the parameter walk above the bound.
    const std::function<bool(const ResolvedType&, int)> contains =
        [&](const ResolvedType& candidate, int depth) -> bool {
        if (candidate.name == "Fn") {
            return true;
        }
        const std::string key = candidate.describeQualified();
        const auto seen = visiting.find(key);
        if (seen != visiting.end() && seen->second <= depth) {
            return false;
        }
        visiting[key] = depth;
        for (const ResolvedType& param : candidate.params) {
            if (contains(param, depth)) {
                return true;
            }
        }
        if (depth >= 128 || !semantic) {
            return false;
        }
        if (const ShapeInfo* shape = semantic->lookupShapeForType(candidate)) {
            const auto bindings =
                buildTypeBindings(shape->typeParams, candidate.params);
            for (const auto& [fieldName, fieldType] : shape->fields) {
                (void)fieldName;
                if (contains(substituteType(fieldType, bindings), depth + 1)) {
                    return true;
                }
            }
        }
        if (const ChoiceInfo* choice =
                semantic->lookupChoiceForType(candidate)) {
            const auto bindings =
                buildTypeBindings(choice->typeParams, candidate.params);
            for (const auto& [tag, variant] : choice->variants) {
                (void)tag;
                for (const ResolvedType& payload : variant.payloadTypes) {
                    if (contains(substituteType(payload, bindings), depth + 1)) {
                        return true;
                    }
                }
            }
        }
        return false;
    };
    return contains(type, 0);
}

bool OwnershipChecker::tokenRootIsParameterOrStatic(
    const BorrowToken& token) const {
    // A capture taken from a binding derived from a parameter
    // (a pick payload `cell` of `Maybe[ref String]`, a local
    // carrier of a parameter view) carries the parameter's
    // implicit provenance: follow the root binding's own
    // borrow tokens to their roots.
    std::unordered_set<std::string> visited;
    std::vector<BorrowToken> work{token};
    while (!work.empty()) {
        const BorrowToken current = work.back();
        work.pop_back();
        if (current.rootBindingIdentity.rfind("static:", 0) ==
            0) {
            return true;
        }
        if (!visited.insert(current.rootBindingIdentity)
                 .second) {
            continue;
        }
        for (const auto& [name, state] : varStates) {
            (void)name;
            if (state.bindingIdentity !=
                current.rootBindingIdentity) {
                continue;
            }
            if (state.isParameter) {
                return true;
            }
            if (state.lexicalBorrow.has_value()) {
                work.push_back(*state.lexicalBorrow);
            }
            for (const BorrowToken& active :
                 state.activeBorrows) {
                if (active.rootBindingIdentity !=
                    current.rootBindingIdentity) {
                    work.push_back(active);
                }
            }
        }
    }
    return false;
}

std::string OwnershipChecker::ownerConflictMessage(
    std::string_view ownerName, const BorrowToken& token,
    std::string_view action) const {
    const auto guardsClosure = [&](const BorrowToken& t) {
        if (t.carrierBindingKey.empty()) {
            return false;
        }
        for (const auto& [name, state] : varStates) {
            (void)name;
            if (state.backendBindingKey ==
                    t.carrierBindingKey &&
                typeContainsFnDeep(state.type) &&
                state.type.name != "Span" &&
                state.type.name != "Str" &&
                state.type.viewKind.empty()) {
                return true;
            }
        }
        return false;
    };
    bool closureGuard = guardsClosure(token);
    if (!closureGuard) {
        const auto ownerIt = varStates.find(
            std::string(ownerName));
        if (ownerIt != varStates.end()) {
            for (const BorrowToken& active :
                 ownerIt->second.activeBorrows) {
                closureGuard =
                    closureGuard || guardsClosure(active);
            }
        }
    }
    if (closureGuard) {
        return "Cannot change `" + std::string(ownerName) +
            "` while a closure that borrows it is still "
            "alive. Hint: finish using the closure first, "
            "or capture the owning value itself instead of "
            "a view of it.";
    }
    return ownerMutationConflictMessage(ownerName, token,
                                        action);
}

std::string OwnershipChecker::pathConflictMessage(
    std::string_view target, const BorrowToken& token) const {
    if (!token.carrierBindingKey.empty()) {
        for (const auto& [name, state] : varStates) {
            (void)name;
            if (state.backendBindingKey ==
                    token.carrierBindingKey &&
                typeContainsFnDeep(state.type) &&
                state.type.name != "Span" &&
                state.type.name != "Str" &&
                state.type.viewKind.empty()) {
                return "Cannot change `" +
                    std::string(target) +
                    "` while a closure that borrows it is "
                    "still alive. Hint: finish using the "
                    "closure first, or capture the owning "
                    "value itself instead of a view of it.";
            }
        }
    }
    return pathMutationConflictMessage(target, token);
}

void OwnershipChecker::checkClosureCarrierScope(
    const AstNode* node, const std::string& carrierKey,
    size_t targetDepth, const std::string& targetName,
    bool targetEscapesFrame) {
    if (carrierKey.empty()) {
        return;
    }
    std::unordered_set<std::string> reportedOwners;
    const auto reportIfEscapes = [&](const BorrowToken& active,
                                     size_t ownerDepth) {
        if (tokenRootIsParameterOrStatic(active)) {
            // Implicit provenance from a parameter source:
            // the caller guards the owner while the target
            // lives, wherever in this frame it is stored.
            return;
        }
        const bool frameEscape = targetEscapesFrame;
        // The capture binding can be nested deeper than the
        // token's owner root (a pick pattern binding a stored
        // Map/Pool value): the capture dies with that binding
        // even when the owner and the target container share
        // the outer scope, so measure the deeper of the two.
        size_t effectiveDepth = ownerDepth;
        std::string effectiveName = active.rootName;
        if (!active.captureSourceBindingIdentity.empty()) {
            if (const auto sourcePosition = findBindingPosition(
                    active.captureSourceBindingIdentity);
                sourcePosition.has_value() &&
                sourcePosition->first > effectiveDepth) {
                effectiveDepth = sourcePosition->first;
                effectiveName = active.captureSourceName;
            }
        }
        if (active.carrierBindingKey != carrierKey ||
            (!frameEscape && effectiveDepth <= targetDepth) ||
            !reportedOwners.insert(effectiveName).second) {
            return;
        }
        if (active.moveCarrierCapture) {
            reportError(
                node,
                "This closure escapes its owner: it holds a view "
                "of `" +
                    effectiveName +
                    "` (a `move` capture copies the view, not the "
                    "owner), so `" +
                    targetName + "` may still be called after `" +
                    effectiveName +
                    "` is gone. Hint: keep the closure inside the "
                    "block where `" +
                    effectiveName +
                    "` lives, or capture the owning value itself "
                    "with `move` instead of a view of it.");
            return;
        }
        reportError(
            node,
            "This borrow-capture closure escapes its owner: `" +
                targetName + "` may still be called after `" +
                effectiveName +
                "` is gone. Hint: keep the closure inside the "
                "block where `" +
                effectiveName +
                "` lives, or capture the owning value with "
                "`move` instead of a view of it.");
    };
    for (const auto& [ownerName, ownerState] : varStates) {
        (void)ownerName;
        for (const BorrowToken& active : ownerState.activeBorrows) {
            const auto ownerPosition =
                findBindingPosition(active.rootBindingIdentity);
            if (ownerPosition.has_value()) {
                reportIfEscapes(active, ownerPosition->first);
            }
        }
    }
    // Owners already out of scope (branch-local captures whose
    // container flowed out of the branch) keep their recorded
    // depth.
    for (const auto& [orphan, ownerDepth] : orphanedCaptureTokens) {
        reportIfEscapes(orphan, ownerDepth);
    }
}

void OwnershipChecker::checkReturnClosureEscape(
    const AstNode* node, const Expr* value, size_t frameDepth) {
    if (!value || !typeContainsFnDeep(typeOfExpr(value))) {
        return;
    }
    std::unordered_set<size_t> pendingIds;
    for (size_t frame = frameDepth;
         frame < pendingClosureCaptureFrames.size(); ++frame) {
        for (const size_t borrowId : pendingClosureCaptureFrames[frame].borrowIds) {
            pendingIds.insert(borrowId);
        }
    }
    // Carriers the returned value mentions (a plain copy, a
    // container binding, a call handing its argument back):
    // their tagged capture tokens travel with the value. A
    // closure literal's body mentions are captures of the new
    // closure, not the value being returned, so the scan does
    // not descend into one.
    std::unordered_set<std::string> carrierKeys;
    const std::function<void(const Expr*)> collect =
        [&](const Expr* current) {
            if (!current || dynamic_cast<const ClosureExpr*>(current)) {
                return;
            }
            if (const auto* ident = dynamic_cast<const IdentExpr*>(current)) {
                if (!ident->backendBindingKey.empty() &&
                    typeContainsFnDeep(typeOfExpr(current))) {
                    carrierKeys.insert(ident->backendBindingKey);
                }
                return;
            }
            if (const auto* call = dynamic_cast<const CallExpr*>(current)) {
                collect(call->callee.get());
                for (const auto& arg : call->args) {
                    collect(arg.get());
                }
            } else if (const auto* member =
                           dynamic_cast<const MemberExpr*>(current)) {
                collect(member->object.get());
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(current)) {
                collect(index->object.get());
                collect(index->index.get());
            } else if (const auto* tuple =
                           dynamic_cast<const TupleExpr*>(current)) {
                for (const auto& element : tuple->elements) {
                    collect(element.get());
                }
            } else if (const auto* array =
                           dynamic_cast<const ArrayExpr*>(current)) {
                for (const auto& element : array->elements) {
                    collect(element.get());
                }
            } else if (const auto* shape =
                           dynamic_cast<const ShapeInitExpr*>(current)) {
                for (const auto& field : shape->fields) {
                    collect(field.value.get());
                }
            } else if (const auto* binary =
                           dynamic_cast<const BinaryExpr*>(current)) {
                collect(binary->left.get());
                collect(binary->right.get());
            } else if (const auto* unary =
                           dynamic_cast<const UnaryExpr*>(current)) {
                collect(unary->operand.get());
            } else if (const auto* borrow =
                           dynamic_cast<const BorrowExpr*>(current)) {
                collect(borrow->target.get());
            } else if (const auto* ifExpr =
                           dynamic_cast<const IfExpr*>(current)) {
                collect(ifExpr->condition.get());
                for (const BlockStmt* block :
                     {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
                    if (!block) {
                        continue;
                    }
                    for (const auto& statement : block->statements) {
                        if (const auto* exprStmt =
                                dynamic_cast<const ExprStmt*>(
                                    statement.get())) {
                            collect(exprStmt->expr.get());
                        }
                    }
                }
            } else if (const auto* pick =
                           dynamic_cast<const PickExpr*>(current)) {
                collect(pick->value.get());
                for (const PickBranch& branch : pick->branches) {
                    if (!branch.body) {
                        continue;
                    }
                    for (const auto& statement : branch.body->statements) {
                        if (const auto* exprStmt =
                                dynamic_cast<const ExprStmt*>(
                                    statement.get())) {
                            collect(exprStmt->expr.get());
                        }
                    }
                }
            }
        };
    collect(value);
    for (const auto& [ownerName, ownerState] : varStates) {
        (void)ownerName;
        for (const BorrowToken& active : ownerState.activeBorrows) {
            if (!pendingIds.count(active.borrowId) &&
                !carrierKeys.count(active.carrierBindingKey)) {
                continue;
            }
            if (tokenRootIsParameterOrStatic(active)) {
                continue;
            }
            if (active.moveCarrierCapture) {
                reportError(
                    node,
                    "This closure escapes its owner: it holds a view "
                    "of `" +
                        active.rootName +
                        "` (a `move` capture copies the view, not "
                        "the owner), so it cannot be returned where "
                        "it may be called after `" +
                        active.rootName +
                        "` is gone. Hint: capture the owning value "
                        "itself with `move`, or keep the closure in "
                        "the function that owns `" +
                        active.rootName + "`.");
                return;
            }
            reportError(
                node,
                "This borrow-capture closure escapes its owner: it "
                "cannot be returned where it may be called after `" +
                    active.rootName +
                    "` is gone. Hint: write `move |...| ...` to take "
                    "ownership of the captures, or keep the closure "
                    "in the function that owns `" +
                    active.rootName + "`.");
            return;
        }
    }
    for (const auto& [orphan, ownerDepth] : orphanedCaptureTokens) {
        (void)ownerDepth;
        if (!pendingIds.count(orphan.borrowId) &&
            !carrierKeys.count(orphan.carrierBindingKey)) {
            continue;
        }
        if (tokenRootIsParameterOrStatic(orphan)) {
            continue;
        }
        if (orphan.moveCarrierCapture) {
            reportError(
                node,
                "This closure escapes its owner: it holds a view "
                "of `" +
                    orphan.rootName +
                    "` (a `move` capture copies the view, not the "
                    "owner), so it cannot be returned where it may "
                    "be called after `" +
                    orphan.rootName +
                    "` is gone. Hint: capture the owning value "
                    "itself with `move`, or keep the closure in "
                    "the function that owns `" +
                    orphan.rootName + "`.");
            return;
        }
        reportError(
            node,
            "This borrow-capture closure escapes its owner: it "
            "cannot be returned where it may be called after `" +
                orphan.rootName +
                "` is gone. Hint: write `move |...| ...` to take "
                "ownership of the captures, or keep the closure "
                "in the function that owns `" +
                orphan.rootName + "`.");
        return;
    }
}

bool OwnershipChecker::callResultSourceUnproven(Expr* source) const {
    auto* call = dynamic_cast<CallExpr*>(source);
    if (!call || !isBorrowCarrierType(typeOfExpr(call))) {
        return false;
    }
    const FunctionSignature* signature =
        resolveCallSignature(call->callee.get());
    const auto methodSignature =
        resolveMethodSignature(call->callee.get());
    // Exact when the callee summary is body-proven (the
    // whole may-set, however wide, even across a module
    // boundary), a builtin receiver/argument source, or a
    // static return. A conservative summary (contract
    // bound, unproven export) and a closure/foreign result
    // keep every candidate owner borrowed.
    return !callSourceInputExprs(call, signature, methodSignature)
                .has_value();
}

std::vector<BorrowToken>
OwnershipChecker::acquireCarrierCandidateTokens(
    Expr* source, const ResolvedType& carrierType,
    const std::string& carrierKey, const AstNode* node,
    size_t targetDepth, bool checkScope) {
    if (!source) {
        return {};
    }
    std::vector<BorrowToken> candidates;
    const auto addCandidate = [&](const BorrowToken& token) {
        if (token.rootBindingIdentity.empty()) {
            return;
        }
        for (const BorrowToken& existing : candidates) {
            if (existing.rootBindingIdentity ==
                    token.rootBindingIdentity &&
                existing.accessPath == token.accessPath) {
                return;
            }
        }
        candidates.push_back(token);
    };
    const auto addCarrierTokens = [&](const std::string& key) {
        if (key.empty() || key == carrierKey) {
            return;
        }
        for (const auto& [ownerName, ownerState] : varStates) {
            (void)ownerName;
            for (const BorrowToken& active : ownerState.activeBorrows) {
                if (active.carrierBindingKey == key) {
                    addCandidate(active);
                }
            }
        }
    };
    const std::function<void(Expr*)> collectCallee =
        [&](Expr* callee) {
        if (!callee) {
            return;
        }
        if (auto* ident = dynamic_cast<IdentExpr*>(callee)) {
            addCarrierTokens(ident->backendBindingKey);
            // The receiver slot itself roots a result that may
            // point into the closure environment, unless the
            // binding proves no owned environment.
            if (closureEnvKnowledgeOf(ident) !=
                ClosureEnvKnowledge::ProvenNoEnv) {
                const auto found = varStates.find(ident->name);
                if (found != varStates.end()) {
                    BorrowToken slot;
                    slot.rootName = ident->name;
                    slot.viewKind = "ref";
                    slot.rootBindingIdentity =
                        found->second.bindingIdentity;
                    addCandidate(slot);
                }
            }
            return;
        }
        if (dynamic_cast<MemberExpr*>(callee) ||
            dynamic_cast<IndexExpr*>(callee)) {
            // `holder.f()` / `fs[i]()`: the projection place
            // is the environment root (field-path precision
            // keeps disjoint field mutation legal), plus any
            // capture tokens tagged on the root binding.
            if (const auto path = resolveBorrowPath(callee)) {
                addCandidate(*path);
            }
            const Expr* root = callee;
            while (root) {
                if (const auto* member =
                        dynamic_cast<const MemberExpr*>(root)) {
                    root = member->object.get();
                } else if (const auto* index =
                               dynamic_cast<const IndexExpr*>(root)) {
                    root = index->object.get();
                } else if (const auto* borrow =
                               dynamic_cast<const BorrowExpr*>(root)) {
                    root = borrow->target.get();
                } else {
                    break;
                }
            }
            if (const auto* rootIdent =
                    dynamic_cast<const IdentExpr*>(root)) {
                addCarrierTokens(rootIdent->backendBindingKey);
            }
            return;
        }
        if (auto* ifExpr = dynamic_cast<IfExpr*>(callee)) {
            for (BlockStmt* block :
                 {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
                if (!block || block->statements.empty()) continue;
                if (auto* tail = dynamic_cast<ExprStmt*>(
                        block->statements.back().get())) {
                    collectCallee(tail->expr.get());
                }
            }
            return;
        }
        if (auto* pick = dynamic_cast<PickExpr*>(callee)) {
            for (auto& branch : pick->branches) {
                if (!branch.body || branch.body->statements.empty()) {
                    continue;
                }
                if (auto* tail = dynamic_cast<ExprStmt*>(
                        branch.body->statements.back().get())) {
                    collectCallee(tail->expr.get());
                }
            }
            return;
        }
        if (dynamic_cast<ClosureExpr*>(callee)) {
            // Immediate literal: its capture tokens are the
            // pending frame just created. An owned-environment
            // literal has no named slot; binding its result
            // is the MIR temporary-escape check's rejection.
            if (!pendingClosureCaptureFrames.empty()) {
                const std::unordered_set<size_t> pending(
                    pendingClosureCaptureFrames.back().borrowIds.begin(),
                    pendingClosureCaptureFrames.back().borrowIds.end());
                for (const auto& [ownerName, ownerState] : varStates) {
                    (void)ownerName;
                    for (const BorrowToken& active :
                         ownerState.activeBorrows) {
                        if (pending.count(active.borrowId)) {
                            addCandidate(active);
                        }
                    }
                }
            }
            return;
        }
        if (auto* call = dynamic_cast<CallExpr*>(callee)) {
            // `identity(f)()`, `arena.get(id)()`: collect the
            // closure-producing call's inputs (the handed-back
            // closure, the arena/pool receiver place).
            if (auto* member =
                    dynamic_cast<MemberExpr*>(call->callee.get())) {
                if (const auto path =
                        resolveBorrowPath(member->object.get())) {
                    addCandidate(*path);
                }
                if (auto* rootIdent = dynamic_cast<IdentExpr*>(
                        member->object.get())) {
                    addCarrierTokens(rootIdent->backendBindingKey);
                }
            }
            for (auto& arg : call->args) {
                if (typeContainsFnDeep(typeOfExpr(arg.get()))) {
                    collectCallee(arg.get());
                }
            }
            return;
        }
    };
    const std::function<void(Expr*)> collect = [&](Expr* current) {
        if (!current) {
            return;
        }
        if (!dynamic_cast<CallExpr*>(current)) {
            if (const auto path = resolveBorrowPath(current)) {
                addCandidate(*path);
                return;
            }
        }
        if (auto* call = dynamic_cast<CallExpr*>(current)) {
            const FunctionSignature* signature =
                resolveCallSignature(call->callee.get());
            const auto methodSignature =
                resolveMethodSignature(call->callee.get());
            if (const auto sourceInputs = callSourceInputExprs(
                    call, signature, methodSignature)) {
                // Exact may-set (builtin source, body-proven
                // set, or static): collect exactly the named
                // source inputs. This path is the fallback
                // when an input's candidate set is unknown
                // (a carrier fn parameter), so collecting
                // every argument would over-bind and
                // collecting one representative would miss
                // the other sources.
                for (const CallSourceInput& input : *sourceInputs) {
                    collect(input.expr);
                }
                return;
            }
            if (const auto path = resolveBorrowPath(current)) {
                addCandidate(*path);
            }
            if (!signature && !methodSignature.has_value()) {
                // Closure call: captures plus the receiver
                // environment place.
                collectCallee(call->callee.get());
            } else if (auto* calleeIdent =
                    dynamic_cast<IdentExpr*>(call->callee.get())) {
                addCarrierTokens(calleeIdent->backendBindingKey);
            }
            // A conservative summary (a contract method, an
            // export the body walk could not prove) and a
            // closure prove nothing narrower: the result may
            // borrow the receiver, any borrow-typed argument,
            // or both, so collect every candidate owner.
            // Collecting only a derived receiver source would
            // miss an argument-sourced result and let the
            // caller mutate that argument's owner under the
            // view (borrow re-audit 2026-12-24).
            if (methodSignature.has_value() &&
                isBorrowCarrierType(typeOfExpr(call))) {
                if (auto* member =
                        dynamic_cast<MemberExpr*>(call->callee.get())) {
                    collect(member->object.get());
                }
            }
            for (auto& arg : call->args) {
                const ResolvedType argType = typeOfExpr(arg.get());
                if (isBorrowCarrierType(argType) ||
                    typeContainsFnDeep(argType)) {
                    collect(arg.get());
                }
            }
            return;
        }
        if (auto* binary = dynamic_cast<BinaryExpr*>(current)) {
            // An operator carrier whose candidate set stayed
            // unknown (an operand provenance the set could
            // not name): collect the proven source operands,
            // or every borrow-typed operand when the set is
            // the conservative bound-dispatch one. Collecting
            // nothing left the binding unguarded, so mutating
            // the source owner under a bound-operator result
            // passed the frontend.
            const FunctionSignature* signature =
                resolveOperatorSignature(binary);
            if (signature &&
                isBorrowCarrierType(typeOfExpr(binary))) {
                Expr* operands[2] = {binary->left.get(),
                                     binary->right.get()};
                if (signature->viewReturnSourceProven &&
                    signature->hasViewReturnSourceSummary()) {
                    for (const size_t source :
                         signature->viewReturnSources()) {
                        if (source < 2) {
                            collect(operands[source]);
                        }
                    }
                } else {
                    for (Expr* operand : operands) {
                        const ResolvedType operandType =
                            typeOfExpr(operand);
                        if (isBorrowCarrierType(operandType) ||
                            typeContainsFnDeep(operandType)) {
                            collect(operand);
                        }
                    }
                }
            }
            return;
        }
        if (auto* ident = dynamic_cast<IdentExpr*>(current)) {
            addCarrierTokens(ident->backendBindingKey);
            return;
        }
        if (auto* borrow = dynamic_cast<BorrowExpr*>(current)) {
            collect(borrow->target.get());
            return;
        }
        if (auto* ifExpr = dynamic_cast<IfExpr*>(current)) {
            for (BlockStmt* block :
                 {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
                if (!block || block->statements.empty()) {
                    continue;
                }
                if (auto* tail = dynamic_cast<ExprStmt*>(
                        block->statements.back().get())) {
                    collect(tail->expr.get());
                }
            }
            return;
        }
        if (auto* pick = dynamic_cast<PickExpr*>(current)) {
            for (auto& branch : pick->branches) {
                if (!branch.body || branch.body->statements.empty()) {
                    continue;
                }
                if (auto* tail = dynamic_cast<ExprStmt*>(
                        branch.body->statements.back().get())) {
                    collect(tail->expr.get());
                }
            }
        }
    };
    // The proven may-set is complete: a safe body may only
    // return a borrow of a borrow-typed input or a static
    // (CAT0114 in the defining body), and a branch merge
    // borrows exactly its branch candidates. Acquire exactly
    // that set. Only an unproven set (a closure call through
    // a fn parameter, a foreign result) falls back to the
    // conservative collection above.
    if (const auto proven = borrowCandidateSet(source)) {
        candidates.clear();
        for (const BorrowToken& token : *proven) {
            addCandidate(token);
        }
    } else {
        collect(source);
    }

    // A Span carrier that contains an fn (`Span[fn]`,
    // `Maybe[Span[fn]]`) takes this candidate path so the
    // capture owners are guarded too, but the candidate
    // reset below downgraded its own owner token to a
    // shared borrow, losing the proven-mutable proof a
    // plain `Span[String]` keeps through
    // resolveBorrowToken: a writable Span[fn] could not be
    // created at all. Resolve the single-token span proof
    // once and restore `ref mut` on exactly the candidate
    // naming that owner place; capture-guard candidates on
    // other owners stay shared, and a shared span source
    // resolves to `ref` and upgrades nothing.
    std::optional<BorrowToken> spanProofToken;
    if (carrierType.name == "Span" ||
        isBorrowedSpanMaybeType(carrierType)) {
        spanProofToken =
            resolveBorrowToken(source, carrierType, false, true);
    }
    // A view over an fn container (`ref mut Vec[fn]`,
    // `ref mut Holder` with an fn field) is exclusive over
    // the container place only; the capture owners a
    // stored closure views stay guarded at their own
    // kind, exactly as the Span[fn] proof above keeps
    // capture candidates shared. Resetting every
    // candidate to the view kind upgraded a shared
    // capture guard to `ref mut` of its owner, so handing
    // an already-stashed container to a second helper
    // (`stash(ref text, ref mut box)` twice, `val r =
    // ref mut box`) conflicted with the very closure it
    // holds. The place candidate is the one naming the
    // borrowed place itself; every other candidate keeps
    // its source kind and nests under its source token.
    std::optional<BorrowToken> viewPlaceToken;
    if (carrierType.isView() && typeContainsFnDeep(carrierType)) {
        const Expr* placeExpr = source;
        if (const auto* borrow =
                dynamic_cast<const BorrowExpr*>(source)) {
            placeExpr = borrow->target.get();
        }
        if (dynamic_cast<const IdentExpr*>(placeExpr) ||
            dynamic_cast<const MemberExpr*>(placeExpr) ||
            dynamic_cast<const IndexExpr*>(placeExpr)) {
            viewPlaceToken = resolveBorrowPath(
                const_cast<Expr*>(placeExpr));
        }
    }
    std::vector<BorrowToken> acquired;
    for (BorrowToken candidate : candidates) {
        const auto ownerPosition =
            findBindingPosition(candidate.rootBindingIdentity);
        if (checkScope && ownerPosition.has_value() &&
            ownerPosition->first > targetDepth) {
            reportError(
                node,
                "Borrowed view `" + carrierType.describeDiagnostic() +
                    "` would still be in use after the value it "
                    "refers to is gone. Hint: keep the view inside "
                    "the block where its owner lives, or return a "
                    "view only from a ref parameter.");
            continue;
        }
        const std::string sourceKind = candidate.viewKind;
        const size_t sourceBorrowId = candidate.borrowId;
        candidate.viewKind = carrierType.isView()
            ? carrierType.viewKind
            : isBorrowedArenaResultType(carrierType)
                ? carrierType.params.front().viewKind
                : "ref";
        if (viewPlaceToken.has_value() &&
            !(candidate.rootBindingIdentity ==
                  viewPlaceToken->rootBindingIdentity &&
              candidate.accessPath ==
                  viewPlaceToken->accessPath)) {
            candidate.viewKind =
                sourceKind.empty() ? "ref" : sourceKind;
        }
        if (spanProofToken.has_value() &&
            spanProofToken->viewKind == "ref mut" &&
            candidate.rootBindingIdentity ==
                spanProofToken->rootBindingIdentity &&
            candidate.accessPath == spanProofToken->accessPath) {
            candidate.viewKind = "ref mut";
        }
        if (candidate.rootBindingIdentity.rfind("static:", 0) ==
                0 &&
            sourceKind == "ref mut") {
            // The claim is exclusive whatever the receiving
            // view kind; seed the root entry an imported
            // claim names (a local root is seeded per
            // function in checkFnDecl).
            candidate.viewKind = "ref mut";
            if (!varStates.contains(candidate.rootName)) {
                TrackedVar root;
                root.type.name = "Pool";
                root.type.category = TypeCategory::Owned;
                root.storageState = StorageState::Initialized;
                root.bindingIdentity =
                    candidate.rootBindingIdentity;
                varStates[candidate.rootName] = std::move(root);
            }
        }
        candidate.borrowId = nextBorrowId++;
        // A token derived from a live carrier token (a copy, a
        // merge branch naming that carrier, a pick payload) is
        // nested under it, as a reborrow is: the source token
        // and its ancestors are suspended, every other active
        // borrow still conflicts. Upgrading a shared source to
        // `ref mut` earns no exemption and conflicts with the
        // source token itself.
        if (sourceBorrowId != 0 &&
            !(candidate.viewKind == "ref mut" &&
              sourceKind != "ref mut") &&
            std::find(candidate.reborrowAncestorIds.begin(),
                      candidate.reborrowAncestorIds.end(),
                      sourceBorrowId) ==
                candidate.reborrowAncestorIds.end()) {
            candidate.reborrowAncestorIds.push_back(
                sourceBorrowId);
        }
        candidate.carrierBindingKey = carrierKey;
        bool alreadyTagged = false;
        if (!carrierKey.empty()) {
            for (const auto& [ownerName, ownerState] : varStates) {
                (void)ownerName;
                for (const BorrowToken& active :
                     ownerState.activeBorrows) {
                    if (active.carrierBindingKey == carrierKey &&
                        active.rootBindingIdentity ==
                            candidate.rootBindingIdentity &&
                        active.accessPath == candidate.accessPath &&
                        active.viewKind == candidate.viewKind) {
                        alreadyTagged = true;
                    }
                }
            }
        }
        if (alreadyTagged) {
            continue;
        }
        if (!candidate.originSpan.isValid()) {
            candidate.originSpan = source->span;
        }
        if (acquireBorrowToken(candidate, source)) {
            acquired.push_back(candidate);
        }
    }
    return acquired;
}

} // namespace claw::frontend
