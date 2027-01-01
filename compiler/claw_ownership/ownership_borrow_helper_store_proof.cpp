#include "claw_ownership/ownership_borrow_helper_store_walker.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <iterator>
#include <limits>

// Helper-store proof (integrasi60 residual, split
// from ownership_borrow_sibling_transfers.cpp): a
// local callee body stores its value parameter into
// a `ref mut` parameter place on every path --
// directly, in both branches of a branch store,
// through a forwarding helper, or as a bound-result
// store whose result the body returns intact --
// beside harmless side expressions (a compute call,
// an f-string, a println, a header read), and never
// drops, extracts, calls, or escapes the value or
// the stored element. The extraction form proves
// every return path hands an element extracted from
// one `ref mut` parameter place back intact.
// Anything else keeps the ordinary conflict; the
// proof never guesses a body is clean.
//
// Integrasi63 residual split the 2,453-line file:
// the walker state lives in
// ownership_borrow_helper_store_walker.h, the
// expression classifier in
// ownership_borrow_helper_store_expr.cpp, and the
// block walk in
// ownership_borrow_helper_store_block.cpp. This
// file keeps the proof entry points, the walker's
// small helpers, and the body setup/finalize.
namespace claw::frontend {

using namespace ownership_detail;

using ProofState = helper_store_detail::ProofState;
using ExprContext = helper_store_detail::ExprContext;

std::optional<OwnershipChecker::HelperStoreProof>
OwnershipChecker::proveHelperStore(FnDecl* fn,
                                   size_t valueIndex) const {
    const auto key = std::pair{fn, valueIndex};
    const auto cached = helperStoreProofCache.find(key);
    if (cached != helperStoreProofCache.end()) {
        return cached->second;
    }
    std::set<std::pair<const FnDecl*, size_t>> visiting;
    auto result =
        proveHelperStoreInner(fn, valueIndex, 0, visiting);
    helperStoreProofCache.emplace(key, result);
    return result;
}

std::optional<OwnershipChecker::HelperStoreProof>
OwnershipChecker::proveHelperExtraction(FnDecl* fn) const {
    const auto cached =
        helperExtractionProofCache.find(fn);
    if (cached != helperExtractionProofCache.end()) {
        return cached->second;
    }
    std::set<const FnDecl*> visiting;
    auto result =
        proveHelperExtractionInner(fn, 0, visiting);
    helperExtractionProofCache.emplace(fn, result);
    return result;
}

bool OwnershipChecker::helperProofPreconditionsHold(
    const HelperStoreProof& proof,
    const std::vector<Expr*>& inputs,
    const Expr* callKey) const {
    for (const auto& [param, path] :
         proof.nonemptyPreconditions) {
        if (param >= inputs.size() || !inputs[param]) {
            return false;
        }
        // The count is the place's count as the
        // call begins: a `ref mut` borrow of the
        // precondition place itself (`ref mut xs`)
        // does not empty it before the helper
        // runs, and another input that could is
        // rejected below, so look through the
        // borrow for the exact count.
        const Expr* counted = inputs[param];
        if (const auto* borrow =
                dynamic_cast<const BorrowExpr*>(
                    counted)) {
            counted = borrow->target.get();
        }
        bool discharged;
        const auto cacheKey =
            std::tuple{callKey, param, path};
        const auto cached =
            callKey
                ? preconditionDischargeCache.find(
                      cacheKey)
                : preconditionDischargeCache.end();
        if (cached !=
            preconditionDischargeCache.end()) {
            discharged = cached->second;
        } else {
            const auto counts =
                provenExactCountsOf(counted);
            const auto found = counts.find(path);
            discharged = found != counts.end() &&
                found->second >= 1;
            if (callKey) {
                preconditionDischargeCache[cacheKey] =
                    discharged;
            }
        }
        if (!discharged) {
            return false;
        }
        // Another input evaluated around this one
        // could empty the container before the
        // helper runs (`stash(bag, drain(ref mut
        // xs), ref xs)`): a plain place/borrow
        // input runs no code and is exact (the
        // disjoint-field target form), anything
        // mentioning the root that may run code
        // keeps the conflict.
        if (const auto place =
                placeRootAndPath(inputs[param])) {
            for (size_t j = 0; j < inputs.size(); ++j) {
                if (j == param || !inputs[j]) {
                    continue;
                }
                if (exprMentionsName(inputs[j],
                                     place->first) &&
                    exprMayRunCode(inputs[j])) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool OwnershipChecker::HelperStoreProofWalker::
    noteForwardedPreconditions(
        const HelperStoreProof& inner,
        const std::vector<const Expr*>& inputs,
        const ProofState& state) {
    for (const auto& [param, path] :
         inner.nonemptyPreconditions) {
        if (param >= inputs.size() || !inputs[param]) {
            return false;
        }
        const Expr* arg = inputs[param];
        const auto place = unwrappedPlace(arg);
        if (place.has_value()) {
            for (size_t j = 0; j < inputs.size(); ++j) {
                if (j == param || !inputs[j]) {
                    continue;
                }
                if (exprMentionsName(inputs[j],
                                     place->first) &&
                    exprMayRunCode(inputs[j])) {
                    return false;
                }
            }
        }
        const auto counts = localCountsOf(arg, state);
        const auto found = counts.find(path);
        if (found != counts.end() && found->second >= 1) {
            continue;
        }
        if (place.has_value()) {
            std::vector<std::string> key{
                place->first};
            key.insert(key.end(),
                       place->second.begin(),
                       place->second.end());
            key.insert(key.end(), path.begin(),
                       path.end());
            if (state.nonemptyPlaces.count(key)) {
                continue;
            }
            // A parameter place (or a local
            // alias of one, integrasi64
            // residual) propagates as this
            // body's own precondition -- except
            // in the zero-scan pass, where a
            // precondition this body cannot
            // discharge locally fails the pass
            // so the conditional walk decides.
            if (!ctx.zeroScanPass) {
                if (const auto outer =
                        preconditionForPlace(*place,
                                             state)) {
                    std::vector<std::string> full =
                        outer->second;
                    full.insert(full.end(),
                                path.begin(),
                                path.end());
                    const auto entry =
                        std::pair{outer->first, full};
                    if (std::find(
                            ctx.nonemptyPreconditions
                                .begin(),
                            ctx.nonemptyPreconditions
                                .end(),
                            entry) ==
                        ctx.nonemptyPreconditions
                            .end()) {
                        ctx.nonemptyPreconditions
                            .push_back(entry);
                    }
                    continue;
                }
            }
        }
        return false;
    }
    return true;
}

// The shared body walk for the store and extraction
// proofs. Returns the proof, or nullopt when any
// path drops, escapes, or fails to store/extract.

std::optional<ResolvedType>
OwnershipChecker::HelperStoreProofWalker::paramType(
    size_t index) const {
    if (index == 0 && hasSelf) {
        return fnSig->receiverType;
    }
    const size_t plain = index - (hasSelf ? 1 : 0);
    if (plain < fnSig->paramTypes.size()) {
        return fnSig->paramTypes[plain];
    }
    return std::nullopt;
}

std::optional<size_t>
OwnershipChecker::HelperStoreProofWalker::paramIndexOf(
    const std::string& name) const {
    for (size_t i = 0; i < ctx.fn->params.size(); ++i) {
        if (ctx.fn->params[i].name == name) {
            return i;
        }
    }
    return std::nullopt;
}

bool OwnershipChecker::HelperStoreProofWalker::noteTarget(
    size_t targetIndex, std::vector<std::string> path) {
if (targetIndex >= ctx.fn->params.size()) {
    return false;
}
const auto targetType = paramType(targetIndex);
if (!targetType.has_value() ||
    targetType->viewKind != "ref mut") {
    return false;
}
if (ctx.target.has_value()) {
    return ctx.target->first == targetIndex &&
        ctx.target->second == path;
}
ctx.target = std::pair{targetIndex,
                       std::move(path)};
ctx.targetName = ctx.fn->params[targetIndex].name;
    return true;
}


// Register a local closure binding as side when
// its literal captures only body locals or
// parameter places (never the value or a pending
// bound result; a capture of the proven target
// is decided by the target scan over the side
// expressions) and its body is a side expression
// or side statements: calling it beside the
// store then reaches neither the value nor the
// target, and a captured parameter that aliases
// the target at the call site conflicts at that
// call's own borrow exactly as the direct
// method-on-parameter form does (integrasi61
// residual, parameter captures integrasi62). A
// closure parameter itself is never registered:
// the caller's closure could capture the
// container. Any other definition of the name
// unregisters it.
void OwnershipChecker::HelperStoreProofWalker::
    noteSideClosure(
        const std::string& name, const Expr* value,
        const std::vector<ProofState>& states) {
ctx.sideClosures.erase(name);
ctx.sideClosureCaptures.erase(name);
ctx.sideClosureViewPlaces.erase(name);
// An alias copy of a registered side closure
// (`val get2 = get`, integrasi65 residual)
// calls exactly as the original does.
if (const auto* ident =
        dynamic_cast<const IdentExpr*>(value);
    ident && ctx.sideClosures.count(ident->name) &&
    name != ctx.valueName &&
    !paramIndexOf(name).has_value()) {
    ctx.sideClosures.insert(name);
    ctx.sideClosureCaptures[name] =
        ctx.sideClosureCaptures[ident->name];
    const auto viewPlace =
        ctx.sideClosureViewPlaces.find(ident->name);
    if (viewPlace != ctx.sideClosureViewPlaces.end()) {
        ctx.sideClosureViewPlaces[name] =
            viewPlace->second;
    }
    return;
}
const auto* closure =
    dynamic_cast<const ClosureExpr*>(value);
if (!closure || name == ctx.valueName ||
    paramIndexOf(name).has_value()) {
    return;
}
for (const ClosureCapture& capture :
     closure->captures) {
    if (capture.name == ctx.valueName) {
        return;
    }
    for (const ProofState& state : states) {
        if (!state.boundResult.empty() &&
            capture.name ==
                state.boundResult) {
            return;
        }
    }
}
const std::string boundName =
    states.empty()
        ? std::string{}
        : states.front().boundResult;
bool side = false;
if (closure->bodyExpr) {
    side = checker.harmlessHelperSideExpr(
        closure->bodyExpr.get(), ctx.valueName,
        boundName, &ctx.sideClosures);
} else if (closure->bodyBlock) {
    side = true;
    for (const auto& stmt :
         closure->bodyBlock->statements) {
        const Expr* stmtExpr = nullptr;
        if (const auto* exprStmt =
                dynamic_cast<
                    const ExprStmt*>(
                    stmt.get())) {
            stmtExpr = exprStmt->expr.get();
        } else if (const auto* bind =
                       dynamic_cast<
                           const BindingStmt*>(
                           stmt.get())) {
            if (bind->tuplePattern ||
                paramIndexOf(bind->name)
                    .has_value() ||
                bind->name == ctx.valueName) {
                side = false;
                break;
            }
            stmtExpr = bind->value.get();
        } else if (const auto* ret =
                       dynamic_cast<
                           const ReturnStmt*>(
                           stmt.get())) {
            stmtExpr = ret->value.get();
        } else if (const auto* assign =
                       dynamic_cast<
                           const AssignStmt*>(
                           stmt.get())) {
            const auto place =
                placeRootAndPath(
                    assign->target.get());
            if (!place.has_value() ||
                place->first == ctx.valueName ||
                paramIndexOf(place->first)
                    .has_value()) {
                side = false;
                break;
            }
            stmtExpr = assign->value.get();
        } else {
            side = false;
            break;
        }
        if (stmtExpr &&
            !checker.harmlessHelperSideExpr(
                stmtExpr, ctx.valueName,
                boundName,
                &ctx.sideClosures)) {
            side = false;
            break;
        }
    }
}
if (side) {
    ctx.sideClosures.insert(name);
    std::set<std::string> captures;
    for (const ClosureCapture& capture :
         closure->captures) {
        captures.insert(capture.name);
    }
    ctx.sideClosureCaptures[name] =
        std::move(captures);
    ctx.sideExprs.push_back(value);
    // A body handing back one place (its full
    // `span()`, a borrow of it, or the place
    // itself, integrasi65 residual): calling
    // the closure returns that place's
    // elements, so a scan over the call result
    // is a scan over the place.
    const Expr* handed = closure->bodyExpr.get();
    if (!handed && closure->bodyBlock &&
        closure->bodyBlock->statements.size() == 1) {
        const Stmt* only =
            closure->bodyBlock->statements.front().get();
        if (const auto* ret =
                dynamic_cast<const ReturnStmt*>(only)) {
            handed = ret->value.get();
        } else if (const auto* exprStmt =
                       dynamic_cast<const ExprStmt*>(
                           only)) {
            handed = exprStmt->expr.get();
        }
    }
    bool view = true;
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(handed)) {
        handed = borrow->target.get();
    } else if (const auto* call =
                   dynamic_cast<const CallExpr*>(handed)) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(
                    call->callee.get());
            member && call->args.empty() &&
            (member->member == "span" ||
             member->member == "clone")) {
            view = member->member == "span";
            handed = member->object.get();
        }
    }
    if (const auto place = placeRootAndPath(handed);
        place.has_value() &&
        place->first != ctx.valueName) {
        ctx.sideClosureViewPlaces[name] = {*place, view};
    }
}
}

// Local exact-count helpers live in
// ownership_borrow_helper_counts.cpp; these
// wrappers bind the checker callbacks.
void OwnershipChecker::HelperStoreProofWalker::
    eraseCountsAtUnder(
        ProofState& state,
        const std::vector<std::string>& key) {
    ownership_detail::helperEraseCountsAtUnder(
        state.localCounts, key);
    for (auto it = state.nonemptyPlaces.begin();
         it != state.nonemptyPlaces.end();) {
        bool under = it->size() >= key.size();
        for (size_t i = 0; under && i < key.size();
             ++i) {
            under = (*it)[i] == key[i] ||
                (key[i] == "[]" &&
                 (*it)[i].size() >= 2 &&
                 (*it)[i].front() == '[');
        }
        it = under ? state.nonemptyPlaces.erase(it)
                   : std::next(it);
    }
    if (!key.empty()) {
        state.placeAliases.erase(key.front());
    }
}

std::optional<std::pair<std::string,
                        std::vector<std::string>>>
OwnershipChecker::HelperStoreProofWalker::
    unwrappedPlace(const Expr* expr) {
    if (const auto place = placeRootAndPath(expr)) {
        return place;
    }
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(
                    call->callee.get());
            member && call->args.empty() &&
            (member->member == "span" ||
             member->member == "clone")) {
            return placeRootAndPath(
                member->object.get());
        }
    }
    return std::nullopt;
}

bool OwnershipChecker::HelperStoreProofWalker::
    mutatedOverlaps(
        const ProofState& state,
        const std::vector<std::string>& key) {
    for (const auto& mutated : state.mutatedPlaces) {
        const size_t shared =
            std::min(mutated.size(), key.size());
        bool overlap = true;
        for (size_t i = 0; overlap && i < shared;
             ++i) {
            overlap = mutated[i] == key[i] ||
                mutated[i] == "[]" ||
                key[i] == "[]";
        }
        if (overlap) {
            return true;
        }
    }
    return false;
}

void OwnershipChecker::HelperStoreProofWalker::
    notePlaceAlias(const std::string& name,
                   const Expr* value,
                   const ProofState& before,
                   ProofState& done) const {
    done.placeAliases.erase(name);
    if (paramIndexOf(name).has_value() ||
        name == ctx.valueName) {
        return;
    }
    // A view spelling (`span()` or an explicit
    // borrow) aliases the origin storage; a
    // plain place or `clone()` copies it.
    bool viewAlias = false;
    const Expr* inner = value;
    if (const auto* borrow =
            dynamic_cast<const BorrowExpr*>(inner)) {
        viewAlias = true;
        inner = borrow->target.get();
    } else if (const auto* call =
                   dynamic_cast<const CallExpr*>(
                       inner)) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(
                    call->callee.get());
            member && call->args.empty() &&
            member->member == "span") {
            viewAlias = true;
        }
    }
    const auto place = unwrappedPlace(inner);
    if (!place.has_value() ||
        place->first == ctx.valueName) {
        return;
    }
    std::vector<std::string> key{place->first};
    key.insert(key.end(), place->second.begin(),
               place->second.end());
    if (const auto param =
            paramIndexOf(place->first)) {
        // The origin must still hold its entry
        // value, or the caller's entry proof
        // says nothing about the local.
        if (mutatedOverlaps(before, key)) {
            return;
        }
        done.placeAliases[name] = {
            {*param, place->second}, viewAlias};
        return;
    }
    const auto alias =
        before.placeAliases.find(place->first);
    if (alias == before.placeAliases.end() ||
        mutatedOverlaps(before, key)) {
        return;
    }
    std::vector<std::string> full =
        alias->second.first.second;
    full.insert(full.end(), place->second.begin(),
                place->second.end());
    done.placeAliases[name] = {
        {alias->second.first.first, full},
        viewAlias || alias->second.second};
}

std::optional<std::pair<size_t,
                        std::vector<std::string>>>
OwnershipChecker::HelperStoreProofWalker::
    preconditionForPlace(
        const std::pair<std::string,
                        std::vector<std::string>>& place,
        const ProofState& state) const {
    if (place.first == ctx.valueName) {
        return std::nullopt;
    }
    std::vector<std::string> key{place.first};
    key.insert(key.end(), place.second.begin(),
               place.second.end());
    if (const auto param =
            paramIndexOf(place.first)) {
        if (mutatedOverlaps(state, key)) {
            return std::nullopt;
        }
        return std::pair{*param, place.second};
    }
    const auto alias =
        state.placeAliases.find(place.first);
    if (alias == state.placeAliases.end() ||
        mutatedOverlaps(state, key)) {
        return std::nullopt;
    }
    if (alias->second.second) {
        // A view alias: an origin mutation
        // since the binding may have emptied
        // the viewed place.
        const size_t origin =
            alias->second.first.first;
        if (origin >= ctx.fn->params.size()) {
            return std::nullopt;
        }
        std::vector<std::string> originKey{
            ctx.fn->params[origin].name};
        originKey.insert(
            originKey.end(),
            alias->second.first.second.begin(),
            alias->second.first.second.end());
        if (mutatedOverlaps(state, originKey)) {
            return std::nullopt;
        }
    }
    std::vector<std::string> full =
        alias->second.first.second;
    full.insert(full.end(), place.second.begin(),
                place.second.end());
    return std::pair{alias->second.first.first,
                     full};
}

ownership_detail::HelperCountMap
OwnershipChecker::HelperStoreProofWalker::localCountsOf(
    const Expr* expr, const ProofState& state) const {
    return ownership_detail::helperLocalCountsOf(
        expr, state.localCounts,
        [this](const Expr* inner) {
            return checker.typeOfExpr(inner);
        });
}

void OwnershipChecker::HelperStoreProofWalker::
    applyCountEffect(
        ProofState& state,
        const std::vector<std::string>& key,
        const std::string& effect) {
    const auto before = state.localCounts.find(key);
    const std::optional<size_t> beforeCount =
        before == state.localCounts.end()
            ? std::nullopt
            : std::optional<size_t>(before->second);
    const bool wasNonempty =
        state.nonemptyPlaces.count(key) != 0 ||
        (beforeCount.has_value() &&
         *beforeCount >= 1);
    // End the lower-bound/alias proofs at and
    // under the key; the exact-count update
    // below still reads the prior count.
    for (auto it = state.nonemptyPlaces.begin();
         it != state.nonemptyPlaces.end();) {
        bool under = it->size() >= key.size();
        for (size_t i = 0; under && i < key.size();
             ++i) {
            under = (*it)[i] == key[i];
        }
        it = under ? state.nonemptyPlaces.erase(it)
                   : std::next(it);
    }
    if (!key.empty()) {
        state.placeAliases.erase(key.front());
    }
    ownership_detail::helperApplyCountEffect(
        state.localCounts, key, effect);
    // Lower-bound proof (integrasi64 residual):
    // a grow/insert leaves at least one element
    // whatever the unknown count was, a keep
    // retains it, and a shrink retains it only
    // from a proven count of two or more. A
    // clear or an uncounted mutation ends it.
    if (effect == "grow" || effect == "insert" ||
        (effect == "keep" && wasNonempty) ||
        (effect == "shrink" &&
         beforeCount.has_value() &&
         *beforeCount >= 2)) {
        state.nonemptyPlaces.insert(key);
    }
    notePlaceMutated(state, key);
}

void OwnershipChecker::HelperStoreProofWalker::
    notePlaceMutated(
        ProofState& state,
        const std::vector<std::string>& key) {
    state.mutatedPlaces.insert(key);
}

void OwnershipChecker::HelperStoreProofWalker::
    eraseSideEffects(const Expr* expr,
                     ProofState& state) const {
    // Calling a side closure that only hands
    // back one place (`val ys = get()` where
    // `get` returns `xs.span()`, integrasi65
    // residual) mutates neither the place nor
    // its captures: the body is exactly that
    // return. Only the arguments' own effects
    // erase.
    if (const auto* call =
            dynamic_cast<const CallExpr*>(expr)) {
        if (const auto* callee =
                dynamic_cast<const IdentExpr*>(
                    call->callee.get());
            callee &&
            ctx.sideClosureViewPlaces.count(
                callee->name)) {
            for (const auto& arg : call->args) {
                eraseSideEffects(arg.get(), state);
            }
            return;
        }
    }
    const auto mutatedBefore = state.mutatedPlaces;
    ownership_detail::helperEraseSideEffects(
        expr, state.localCounts, &state.mutatedPlaces,
        ctx.sideClosureCaptures,
        [this](const Expr* callee) {
            return checker.resolveCallSignature(callee);
        },
        [this](const Expr* callee) {
            return checker.resolveMethodSignature(callee);
        });
    // A place a side expression may have
    // mutated keeps no lower-bound proof, and
    // a local alias rooted there is no longer
    // the entry value (integrasi64 residual).
    for (const auto& mutated : state.mutatedPlaces) {
        if (mutatedBefore.count(mutated)) {
            continue;
        }
        for (auto it = state.nonemptyPlaces.begin();
             it != state.nonemptyPlaces.end();) {
            const size_t shared =
                std::min(it->size(), mutated.size());
            bool overlap = true;
            for (size_t i = 0;
                 overlap && i < shared; ++i) {
                overlap = (*it)[i] == mutated[i] ||
                    (*it)[i] == "[]" ||
                    mutated[i] == "[]";
            }
            it = overlap
                ? state.nonemptyPlaces.erase(it)
                : std::next(it);
        }
        if (!mutated.empty()) {
            state.placeAliases.erase(mutated.front());
        }
    }
}

std::optional<long long>
OwnershipChecker::HelperStoreProofWalker::evalLiteralInt(
    const Expr* expr) const {
    return ownership_detail::helperEvalLiteralInt(
        expr, ctx.literalBindings);
}

std::optional<bool>
OwnershipChecker::HelperStoreProofWalker::
    evalLiteralCondition(const Expr* expr) const {
    return ownership_detail::helperEvalLiteralCondition(
        expr, ctx.literalBindings);
}

// The shared body walk for the store and extraction
// proofs. Returns the proof, or nullopt when any
// path drops, escapes, or fails to store/extract.
std::optional<OwnershipChecker::HelperStoreProof>
OwnershipChecker::proveHelperBody(FnDecl* fn,
                const std::string& valueName,
                bool extractionMode, int depth,
                std::set<std::pair<const FnDecl*, size_t>>&
                    visitingStore,
                std::set<const FnDecl*>&
                    visitingExtraction) const {
    if (!fn || !fn->body || depth > 4) {
        return std::nullopt;
    }
    const FunctionSignature* fnSig =
        semantic
            ? semantic->lookupFunctionSignature(fn)
            : nullptr;
    if (!fnSig) {
        return std::nullopt;
    }
    // Exact pre-filter: a proof exists only
    // with a proven target, and the target is
    // set only by noteTarget, which admits
    // only a `ref mut` parameter (the receiver
    // included). A callee with no `ref mut`
    // parameter therefore proves nothing in
    // either walk below, whatever its body
    // spells, so both walks are skipped
    // instead of re-deriving that per call.
    // The parameter types read here are the
    // same ones noteTarget reads through
    // paramType, so the filter admits exactly
    // the callees the walks could prove.
    {
        const bool hasSelf = !fn->params.empty() &&
            fn->params.front().isSelf;
        bool hasRefMutTarget = false;
        for (size_t i = 0;
             i < fn->params.size() && !hasRefMutTarget;
             ++i) {
            std::optional<ResolvedType> type;
            if (i == 0 && hasSelf) {
                type = fnSig->receiverType;
            } else {
                const size_t plain =
                    i - (hasSelf ? 1 : 0);
                if (plain < fnSig->paramTypes.size()) {
                    type = fnSig->paramTypes[plain];
                }
            }
            hasRefMutTarget = type.has_value() &&
                type->viewKind == "ref mut";
        }
        if (!hasRefMutTarget) {
            return std::nullopt;
        }
    }
    // Two walks (integrasi64 residual): first
    // the zero-scan pass, where an unknown-count
    // scan may run zero times and no nonempty
    // precondition is recorded, so a side scan
    // beside an unconditional store proves
    // unconditional; only when that fails does
    // the conditional walk record the
    // preconditions a caller must discharge.
    for (const bool zeroScanPass : {true, false}) {
    HelperStoreProofWalker walker{*this};
    walker.fnSig = fnSig;
    walker.hasSelf = !fn->params.empty() &&
        fn->params.front().isSelf;
    walker.ctx.fn = fn;
    walker.ctx.valueName = valueName;
    walker.ctx.extractionMode = extractionMode;
    walker.ctx.depth = depth;
    walker.ctx.visitingStore = &visitingStore;
    walker.ctx.visitingExtraction = &visitingExtraction;
    walker.ctx.zeroScanPass = zeroScanPass;

    const bool returnsValue =
        fnSig->returnType.name != "Unit";
    auto fallthrough = walker.proveBlock(
        fn->body.get(), std::vector{ProofState{}}, 0,
        returnsValue
            ? std::optional<ExprContext>(
                  ExprContext::Return)
            : std::nullopt,
        "");
    if (!fallthrough.has_value() ||
        !walker.ctx.target.has_value()) {
        continue;
    }
    for (const ProofState& state : *fallthrough) {
        // Falling off the end is the Unit return: the
        // value must be stored and no bound result
        // may drop with the frame. A value-returning
        // body falling through has no tail value to
        // carry a bound result out.
        if (!state.stored ||
            !state.boundResult.empty()) {
            fallthrough = std::nullopt;
            break;
        }
    }
    if (!fallthrough.has_value()) {
        continue;
    }
    if (walker.returns.empty() && fallthrough->empty()) {
        continue;
    }
    // The proven target is mentioned only as a
    // header read's receiver in every side
    // expression, and never as an assign target: any
    // other mention (a pop, a reset, a hand-off, an
    // extraction beside the store) could drop the
    // stored element before the carrier's last use.
    for (const Expr* side : walker.ctx.sideExprs) {
        if (!targetOnlyHeaderRead(
                side, walker.ctx.targetName,
                walker.ctx.target->second)) {
            fallthrough = std::nullopt;
            break;
        }
    }
    if (fallthrough.has_value()) {
        for (const Expr* iterable :
             walker.ctx.sideScanIterables) {
            if (!targetOnlyScanIterable(
                    iterable,
                    walker.ctx.targetName,
                    walker.ctx.target->second)) {
                fallthrough = std::nullopt;
                break;
            }
        }
    }
    for (const Expr* target : walker.ctx.assignTargets) {
        // An assign to a disjoint field of the
        // target root (`shelf.other = 1` beside the
        // proven `shelf.bags`) drops nothing of the
        // stored element; an overlapping assign
        // target keeps the conflict.
        if (!targetOnlyHeaderRead(
                target, walker.ctx.targetName,
                walker.ctx.target->second)) {
            fallthrough = std::nullopt;
            break;
        }
    }
    HelperStoreProof proof;
    proof.targetParam = walker.ctx.target->first;
    proof.path = walker.ctx.target->second;
    proof.handBackIncoming = walker.ctx.handBackIncoming;
    proof.handBackOld = walker.ctx.handBackOld;
    proof.paramPlaceParam = walker.ctx.paramPlaceParam;
    proof.countUnproven = walker.ctx.countUnproven;
    if (!fallthrough.has_value()) {
        continue;
    }
    proof.nonemptyPreconditions =
        walker.ctx.nonemptyPreconditions;
    return proof;
    }
    return std::nullopt;
}

std::optional<OwnershipChecker::HelperStoreProof>
OwnershipChecker::proveHelperStoreInner(
    FnDecl* fn, size_t valueIndex, int depth,
    std::set<std::pair<const FnDecl*, size_t>>&
        visiting) const {
    if (!fn || !fn->body || depth > 4 ||
        valueIndex >= fn->params.size() ||
        fn->params[valueIndex].isSelf ||
        !visiting.emplace(fn, valueIndex).second) {
        return std::nullopt;
    }
    const FunctionSignature* fnSig =
        semantic ? semantic->lookupFunctionSignature(fn)
                 : nullptr;
    if (!fnSig) {
        return std::nullopt;
    }
    const bool hasSelf = !fn->params.empty() &&
        fn->params.front().isSelf;
    const size_t plain =
        valueIndex - (hasSelf ? 1 : 0);
    if (plain >= fnSig->paramTypes.size() ||
        !fnSig->paramTypes[plain].viewKind.empty()) {
        return std::nullopt;
    }
    std::set<const FnDecl*> visitingExtraction;
    auto result = proveHelperBody(
        fn, fn->params[valueIndex].name, false, depth,
        visiting, visitingExtraction);
    visiting.erase({fn, valueIndex});
    return result;
}

std::optional<OwnershipChecker::HelperStoreProof>
OwnershipChecker::proveHelperExtractionInner(
    FnDecl* fn, int depth,
    std::set<const FnDecl*>& visiting) const {
    if (!fn || !fn->body || depth > 4 ||
        !visiting.emplace(fn).second) {
        return std::nullopt;
    }
    std::set<std::pair<const FnDecl*, size_t>>
        visitingStore;
    auto result = proveHelperBody(
        fn, "\x1fnone", true, depth, visitingStore,
        visiting);
    visiting.erase(fn);
    return result;
}


} // namespace claw::frontend
