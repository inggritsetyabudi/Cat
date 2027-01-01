#include "claw_ownership/ownership_internal.h"
#include "claw_ownership/ownership_provparam_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>

namespace claw::frontend {

using namespace ownership_detail;

namespace ownership_detail {

// A plain scalar owned input cannot be the owner a
// closure borrows in a way a change invalidates: the
// value is copied into the callee and no view bits point
// into the caller's slot. Everything else owned (String,
// Vec, shape, container, choice payload) may be changed,
// consumed, or dropped by the callee.
bool plainScalarType(const ResolvedType& type) {
    static const std::unordered_set<std::string> plain = {
        "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128",
        "Float16", "Float32", "Float64", "Float128",
        "USize", "ISize", "Bool", "Char", "Unit"};
    return plain.contains(type.name) && type.viewKind.empty() &&
        type.params.empty();
}

bool pathIsPrefix(const std::vector<std::string>& prefix,
                  const std::vector<std::string>& path) {
    if (prefix.size() > path.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (prefix[i] != path[i] &&
            !isIndexedPathSegment(prefix[i]) &&
            !isIndexedPathSegment(path[i])) {
            return false;
        }
    }
    return true;
}

bool pathsOverlap(const std::vector<std::string>& left,
                  const std::vector<std::string>& right) {
    return pathIsPrefix(left, right) || pathIsPrefix(right, left);
}

std::string joinPath(const std::vector<std::string>& path) {
    std::string joined;
    for (const std::string& step : path) {
        joined += "/" + step;
    }
    return joined;
}

// Match a declaration pattern against an actual type,
// binding generic parameters (the claim summary rule).
bool matchPattern(
    const ResolvedType& pattern, const ResolvedType& actual,
    std::unordered_map<std::string, ResolvedType>& bindings) {
    const auto strip = [](ResolvedType type) {
        if (!(type.name == "Str" && type.viewKind == "ref")) {
            type.viewKind.clear();
            type.viewScope.clear();
        }
        if (type.category == TypeCategory::View) {
            type.category = TypeCategory::Owned;
        }
        return type;
    };
    if (pattern.isGeneric) {
        const ResolvedType value = strip(actual);
        const auto found = bindings.find(pattern.name);
        if (found == bindings.end()) {
            bindings[pattern.name] = value;
            return true;
        }
        return sameType(found->second, value);
    }
    const ResolvedType patternBase = strip(pattern);
    const ResolvedType actualBase = strip(actual);
    if (!patternBase.nominalIdentity.empty() &&
        !actualBase.nominalIdentity.empty()) {
        if (patternBase.nominalIdentity !=
            actualBase.nominalIdentity) {
            return false;
        }
    } else if (canonicalTypeName(patternBase.name) !=
               canonicalTypeName(actualBase.name)) {
        return false;
    }
    if (patternBase.params.size() != actualBase.params.size()) {
        return false;
    }
    bool matched = true;
    for (size_t i = 0; i < patternBase.params.size(); ++i) {
        matched = matchPattern(patternBase.params[i],
                               actualBase.params[i], bindings) &&
            matched;
    }
    return matched;
}

} // namespace ownership_detail

// Candidate owners of a closure literal. The literal
// itself is a closure value: handing it to a plain `fn`
// parameter hands over whatever its captures borrow, and
// a maker literal (`move || make_len(ref text)`) also
// carries the provenance of the closure it returns, one
// depth down. Without this set the maker-parameter form
// proved no owner and the returned closure read a
// changed owner. A capture of a carrier/fn value names
// that value's candidates; a returned value names its
// own candidates in this frame (closure parameters and
// body locals are unknown here, so a return naming one
// keeps the whole set unknown instead of guessed).
std::optional<std::vector<BorrowToken>>
OwnershipChecker::closureLiteralCandidates(ClosureExpr* closure,
                                           int depth) const {
    if (!closure || depth > 8) {
        return std::nullopt;
    }
    std::vector<BorrowToken> candidates;
    const auto add = [&](const BorrowToken& token) {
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
    std::unordered_set<std::string> paramNames;
    for (const auto& param : closure->params) {
        paramNames.insert(param.name);
    }
    for (const ClosureCapture& capture : closure->captures) {
        const auto found = varStates.find(capture.name);
        if (found == varStates.end()) {
            continue;
        }
        const ResolvedType& captureType = found->second.type;
        if (isBorrowCarrierType(captureType) ||
            typeContainsFnDeep(captureType)) {
            IdentExpr ident;
            ident.name = capture.name;
            ident.backendBindingKey =
                found->second.backendBindingKey;
            if (const auto set = borrowCandidateSet(&ident)) {
                for (const BorrowToken& token : *set) {
                    add(token);
                }
            } else if (found->second.lexicalBorrow.has_value()) {
                add(*found->second.lexicalBorrow);
            } else if (!found->second.bindingIdentity.empty()) {
                BorrowToken token;
                token.rootName = capture.name;
                token.viewKind = "ref";
                token.rootBindingIdentity =
                    found->second.bindingIdentity;
                add(token);
            }
        }
    }
    // The returned value's provenance, when the literal
    // returns a closure/carrier: every return expression
    // and the tail, in this frame.
    const ResolvedType literalType = typeOfExpr(closure);
    const bool returnsFnDeep =
        literalType.name == "Fn" && !literalType.params.empty() &&
        typeContainsFnDeep(literalType.params.back());
    const bool returnsCarrier =
        literalType.name == "Fn" && !literalType.params.empty() &&
        isBorrowCarrierType(literalType.params.back());
    if (returnsFnDeep || returnsCarrier) {
        std::vector<Expr*> returnExprs;
        const std::function<void(const BlockStmt*)> collect =
            [&](const BlockStmt* block) {
                if (!block) {
                    return;
                }
                for (size_t i = 0; i < block->statements.size();
                     ++i) {
                    const Stmt* stmt = block->statements[i].get();
                    const bool last =
                        i + 1 == block->statements.size();
                    if (const auto* ret =
                            dynamic_cast<const ReturnStmt*>(stmt)) {
                        if (ret->value) {
                            returnExprs.push_back(ret->value.get());
                        }
                    } else if (const auto* exprStmt =
                                   dynamic_cast<const ExprStmt*>(
                                       stmt)) {
                        if (last && exprStmt->expr) {
                            returnExprs.push_back(
                                exprStmt->expr.get());
                        }
                    } else if (const auto* ifStmt =
                                   dynamic_cast<const IfStmt*>(
                                       stmt)) {
                        collect(ifStmt->thenBlock.get());
                        collect(ifStmt->elseBlock.get());
                    } else if (const auto* pick =
                                   dynamic_cast<const PickStmt*>(
                                       stmt)) {
                        for (const auto& branch : pick->branches) {
                            collect(branch.body.get());
                        }
                    } else if (const auto* loop =
                                   dynamic_cast<const LoopStmt*>(
                                       stmt)) {
                        collect(loop->body.get());
                    } else if (const auto* scan =
                                   dynamic_cast<const ScanStmt*>(
                                       stmt)) {
                        collect(scan->body.get());
                    } else if (const auto* scope =
                                   dynamic_cast<const ScopeStmt*>(
                                       stmt)) {
                        collect(scope->body.get());
                    } else if (const auto* nested =
                                   dynamic_cast<const BlockStmt*>(
                                       stmt)) {
                        collect(nested);
                    }
                }
            };
        if (closure->bodyExpr) {
            returnExprs.push_back(closure->bodyExpr.get());
        }
        collect(closure->bodyBlock.get());
        for (Expr* value : returnExprs) {
            if (auto* inner =
                    dynamic_cast<ClosureExpr*>(value)) {
                const auto set =
                    closureLiteralCandidates(inner, depth + 1);
                if (!set.has_value()) {
                    return std::nullopt;
                }
                for (const BorrowToken& token : *set) {
                    add(token);
                }
                continue;
            }
            const auto set = borrowCandidateSet(value);
            if (!set.has_value()) {
                // A return naming a closure parameter or a
                // body local cannot be proven in this
                // frame; a proven-empty return (a static
                // closure) adds nothing.
                if (!isStaticBorrowExpr(value)) {
                    return std::nullopt;
                }
                continue;
            }
            for (const BorrowToken& token : *set) {
                if (token.rootBindingIdentity.rfind(
                        "static:", 0) == 0) {
                    // A static Pool claim the returned
                    // value makes (`|| pool.take()`,
                    // `|| claim()`) is not provenance the
                    // closure value holds: nothing is
                    // borrowed until the closure is
                    // called, and the claim summary
                    // stamps that root on the call result
                    // then, so a second live claim still
                    // conflicts. Guarding the closure (or
                    // a container holding it) with the
                    // claim root made the first extracted
                    // call conflict with itself. An
                    // already-live claimed handle the
                    // closure captures is guarded by the
                    // capture candidates above, not here.
                    continue;
                }
                if (paramNames.contains(token.rootName) &&
                    !varStates.contains(token.rootName)) {
                    return std::nullopt;
                }
                BorrowToken adjusted = token;
                // A returned closure borrowing an owned
                // capture borrows this literal's
                // environment slot, not the caller's
                // binding the capture moved from: the
                // `$env` path keeps the guard on the
                // maker value itself, so dropping the
                // maker under the result conflicts while
                // rebinding the moved-from slot stays
                // legal. A carrier capture (`ref T`
                // parameter) keeps its parameter source.
                for (const ClosureCapture& capture :
                     closure->captures) {
                    if (capture.name != token.rootName) {
                        continue;
                    }
                    const auto found =
                        varStates.find(capture.name);
                    if (found != varStates.end() &&
                        !isBorrowCarrierType(
                            found->second.type) &&
                        !typeContainsFnDeep(
                            found->second.type) &&
                        (adjusted.accessPath.empty() ||
                         adjusted.accessPath.front() !=
                             "$env")) {
                        adjusted.accessPath.insert(
                            adjusted.accessPath.begin(),
                            "$env");
                    }
                }
                add(adjusted);
            }
        }
    }
    return candidates;
}

namespace {

struct ProvInput {
    Expr* expr = nullptr;
    ResolvedType actual;
    ResolvedType param;
    bool mayHoldFn = false;
    bool changeable = false;
    bool owned = false;
    std::optional<BorrowToken> place;
    std::vector<BorrowToken> candidates;
    bool candidatesKnown = false;
};

} // namespace

// Scan one call's inputs for provenance aliases before
// any argument evaluates: a closure-carrying input whose
// candidate owner is the place another input lets the
// callee change. The candidate set is read now because
// evaluating the arguments consumes bindings and ends
// guard tokens the set is read from.
OwnershipChecker::ProvParamCallFrame
OwnershipChecker::provParamScanCall(
    CallExpr* call, const FunctionSignature* signature,
    const std::optional<MethodSignature>& methodSignature) {
    ProvParamCallFrame frame;
    if (!call) {
        return frame;
    }
    frame.isMethod = methodSignature.has_value();
    const FunctionSignature* sig =
        methodSignature.has_value() ? &methodSignature->function
                                    : signature;
    std::vector<ProvInput> inputs;
    const auto addInput = [&](Expr* expr,
                              const ResolvedType& paramType) {
        ProvInput input;
        input.expr = expr;
        input.actual = expr ? typeOfExpr(expr) : makeUnknownType();
        input.param = paramType;
        inputs.push_back(std::move(input));
        frame.inputs.push_back(expr);
        frame.inputTypes.push_back(inputs.back().actual);
        frame.paramTypes.push_back(paramType);
    };
    if (methodSignature.has_value()) {
        if (auto* member =
                dynamic_cast<MemberExpr*>(call->callee.get())) {
            addInput(member->object.get(),
                     methodSignature->receiverType);
        }
    }
    for (size_t i = 0; i < call->args.size(); ++i) {
        const ResolvedType paramType =
            sig && i < sig->paramTypes.size()
                ? sig->paramTypes[i]
                : makeUnknownType();
        addInput(call->args[i].get(), paramType);
    }
    for (ProvInput& input : inputs) {
        if (!input.expr) {
            continue;
        }
        // The instantiated type decides: a generic `T`
        // bound to a closure/container carries, but a
        // generic parameter bound to a concrete carrier
        // (`Maybe[Span[T]]`) or plain value does not
        // become a plain-`fn` source merely because its
        // parameter spelling is `T`; the ordinary borrow
        // guard for that carrier argument stays in force.
        // Only an unknown actual type falls back to the
        // parameter spelling.
        input.mayHoldFn =
            typeContainsFnDeep(input.actual) ||
            input.actual.isGeneric ||
            (input.actual.isUnknown() &&
             (typeContainsFnDeep(input.param) ||
              input.param.isGeneric));
        const ResolvedType effective =
            input.actual.isUnknown() ? input.param : input.actual;
        const bool refMutPlace =
            effective.viewKind == "ref mut" ||
            input.param.viewKind == "ref mut";
        input.owned = effective.isOwned() &&
            !plainScalarType(effective);
        input.changeable = refMutPlace || input.owned ||
            effective.isGeneric ||
            (input.actual.isUnknown() &&
             input.param.isGeneric);
        if (input.changeable &&
            (dynamic_cast<IdentExpr*>(input.expr) ||
             dynamic_cast<MemberExpr*>(input.expr) ||
             dynamic_cast<IndexExpr*>(input.expr) ||
             dynamic_cast<BorrowExpr*>(input.expr))) {
            // Only a place input names storage the callee
            // may change. A call/closure temporary's
            // resolved borrow path names its candidate
            // owner, which would alias every container
            // holding a closure from that owner against
            // the closure being stored into it.
            input.place = resolveBorrowPath(input.expr);
            if (input.place.has_value() &&
                input.place->rootBindingIdentity.empty()) {
                input.place.reset();
            }
        }
        if (input.mayHoldFn) {
            if (auto* literal =
                    dynamic_cast<ClosureExpr*>(input.expr)) {
                if (const auto set =
                        closureLiteralCandidates(literal, 0)) {
                    input.candidates = *set;
                    input.candidatesKnown = true;
                }
            } else if (const auto set =
                           borrowCandidateSet(input.expr)) {
                input.candidates = *set;
                input.candidatesKnown = true;
            }
            {
                // Guard tokens tagged with the binding
                // key on the owner states are candidates
                // beside the general candidate set, not
                // only when that set is unknown: an owned
                // shape holding a closure (`Holder { f }`
                // from a maker) proves the known-empty
                // set for the shape value itself, while
                // the closure's capture guard on the
                // owner names the provenance the pair
                // check must see. A container/closure
                // binding whose set is unknown (a
                // `Vec[fn]`/`Pool[fn]` slot, a maker-call
                // result) is covered by the same tokens.
                const Expr* root = input.expr;
                while (root) {
                    if (const auto* member =
                            dynamic_cast<const MemberExpr*>(
                                root)) {
                        root = member->object.get();
                    } else if (const auto* index =
                                   dynamic_cast<const IndexExpr*>(
                                       root)) {
                        root = index->object.get();
                    } else if (const auto* borrow =
                                   dynamic_cast<const BorrowExpr*>(
                                       root)) {
                        root = borrow->target.get();
                    } else {
                        break;
                    }
                }
                if (const auto* ident =
                        dynamic_cast<const IdentExpr*>(root)) {
                    const auto stateIt =
                        varStates.find(ident->name);
                    if (stateIt != varStates.end() &&
                        !stateIt->second.backendBindingKey
                             .empty()) {
                        for (const auto& [ownerName, ownerState] :
                             varStates) {
                            (void)ownerName;
                            for (const BorrowToken& active :
                                 ownerState.activeBorrows) {
                                if (active.carrierBindingKey !=
                                    stateIt->second
                                        .backendBindingKey) {
                                    continue;
                                }
                                bool duplicate = false;
                                for (const BorrowToken& existing :
                                     input.candidates) {
                                    duplicate = duplicate ||
                                        (existing
                                                 .rootBindingIdentity ==
                                             active
                                                 .rootBindingIdentity &&
                                         existing.accessPath ==
                                             active.accessPath);
                                }
                                if (!duplicate) {
                                    input.candidates.push_back(
                                        active);
                                }
                            }
                        }
                        input.candidatesKnown =
                            input.candidatesKnown ||
                            !input.candidates.empty();
                    }
                }
            }
            // A maker value (a closure returning a
            // closure/carrier) whose candidate is its
            // own slot: the result may borrow the
            // maker's environment, so the candidate
            // path is strictly inside the slot place
            // and the pair check seeds the callee with
            // the maker as both source and changed
            // owner (its drop at frame exit then
            // conflicts with an escaping result).
            if (input.actual.name == "Fn" &&
                !input.actual.params.empty() &&
                (typeContainsFnDeep(
                     input.actual.params.back()) ||
                 isBorrowCarrierType(
                     input.actual.params.back()))) {
                const Expr* root = input.expr;
                while (root) {
                    if (const auto* member =
                            dynamic_cast<const MemberExpr*>(
                                root)) {
                        root = member->object.get();
                    } else if (const auto* index =
                                   dynamic_cast<const IndexExpr*>(
                                       root)) {
                        root = index->object.get();
                    } else if (const auto* borrow =
                                   dynamic_cast<const BorrowExpr*>(
                                       root)) {
                        root = borrow->target.get();
                    } else {
                        break;
                    }
                }
                if (const auto* ident =
                        dynamic_cast<const IdentExpr*>(root)) {
                    const auto stateIt =
                        varStates.find(ident->name);
                    if (stateIt != varStates.end()) {
                        for (BorrowToken& candidate :
                             input.candidates) {
                            if (candidate
                                        .rootBindingIdentity ==
                                    stateIt->second
                                        .bindingIdentity &&
                                (candidate.accessPath.empty() ||
                                 candidate.accessPath.front() !=
                                     "$env")) {
                                candidate.accessPath.insert(
                                    candidate.accessPath.begin(),
                                    "$env");
                            }
                        }
                    }
                }
            }
            // A container/field value whose candidate set
            // is still unknown may hold a closure
            // borrowing any owner; that unknown is not
            // guessed here (a plain parameter forward's
            // provenance is the enclosing body's pair
            // seed, decided by its own recheck).
        }
    }
    for (ProvInput& input : inputs) {
        // A maker literal has no place of its own; its
        // environment candidate names the capture slot
        // it will drop with, which is the changed
        // place for the self-alias.
        if (!input.place.has_value() &&
            dynamic_cast<ClosureExpr*>(input.expr)) {
            for (const BorrowToken& candidate :
                 input.candidates) {
                if (!candidate.accessPath.empty() &&
                    candidate.accessPath.front() == "$env") {
                    BorrowToken place = candidate;
                    place.accessPath.erase(
                        place.accessPath.begin());
                    place.viewKind = "ref mut";
                    input.place = place;
                    input.changeable = true;
                    break;
                }
            }
        }
    }
    // Builtin container methods that never call the
    // closures already stored in the receiver: storing
    // (push/alloc/insert/replace), view derivation
    // (span/try_span/get/get_mut and their try_ forms),
    // extraction that hands the element back
    // (pop/remove), plain reads
    // (len/is_empty/capacity/contains), and `reset`.
    // Reset drops every stored closure, but dropping a
    // closure never calls it and Cat drop glue runs no
    // user code: it only frees the environment and its
    // owned captures, never reading through a borrowed
    // view of a sibling field. A sibling closure that
    // borrows a stored element's environment, and a
    // live view into the receiver, are guarded by
    // their own carrier tokens against this mutation
    // of the receiver place, exactly as against a
    // pop-and-drop method, so the receiver's own
    // over-approximate root candidate is not a pair
    // against the reset itself (`self.a.reset()` in a
    // method over its own Arena/Pool field).
    const bool receiverBuiltin =
        methodSignature.has_value() &&
        methodSignature->isBuiltin &&
        (methodSignature->name == "push" ||
         methodSignature->name == "try_push" ||
         methodSignature->name == "alloc" ||
         methodSignature->name == "try_alloc" ||
         methodSignature->name == "insert" ||
         methodSignature->name == "replace" ||
         methodSignature->name == "span" ||
         methodSignature->name == "try_span" ||
         methodSignature->name == "get" ||
         methodSignature->name == "get_mut" ||
         methodSignature->name == "try_get" ||
         methodSignature->name == "try_get_mut" ||
         methodSignature->name == "pop" ||
         methodSignature->name == "remove" ||
         methodSignature->name == "len" || methodSignature->name == "chars_count" ||
         methodSignature->name == "is_empty" ||
         methodSignature->name == "capacity" ||
         methodSignature->name == "contains" ||
         methodSignature->name == "reset");
    for (size_t s = 0; s < inputs.size(); ++s) {
        if (!inputs[s].mayHoldFn) {
            continue;
        }
        for (size_t m = 0; m < inputs.size(); ++m) {
            if (!inputs[m].changeable ||
                !inputs[m].place.has_value()) {
                continue;
            }
            if (receiverBuiltin && s == 0 && m == 0) {
                // The builtin does not call the closures
                // already in the receiver (reset only
                // drops them, see above), so the
                // receiver container's own
                // over-approximate root candidate is not a
                // pair against the operation itself
                // (`self.fs.push(f)`, `self.fs.span()`, and
                // `self.fs.len()` in a method definition
                // over its own field). A view or element
                // handed back carries the receiver's
                // provenance to the caller, whose guard
                // tokens still reject changing the captured
                // owner before the last call. Argument
                // candidates still pair against the
                // receiver place below.
                continue;
            }
            for (const BorrowToken& candidate :
                 inputs[s].candidates) {
                if (candidate.rootBindingIdentity !=
                    inputs[m].place->rootBindingIdentity) {
                    continue;
                }
                if (!pathsOverlap(candidate.accessPath,
                                  inputs[m].place->accessPath)) {
                    continue;
                }
                BorrowToken effectiveCandidate = candidate;
                if (s == m &&
                    candidate.accessPath ==
                        inputs[m].place->accessPath) {
                    // The closure is created from this very
                    // carrier (`make_push(ref mut text)`):
                    // its guard token, not a pair, protects
                    // the owner. A closure stored inside a
                    // changed place (candidate path strictly
                    // inside) is a pair. One exception: a
                    // live guard token at exactly this
                    // place (the seeded pair guard inside
                    // a forwarding helper's recheck, a
                    // stored-element guard on the
                    // container) names a closure the
                    // callee may change the container
                    // under: record the alias with that
                    // guard so the `ref mut` view
                    // creation defers to the pair check,
                    // which rechecks the callee body
                    // (`stash(m, ref mut makers)` inside
                    // `stash_forward` is exact exactly as
                    // the direct `makers.push(m)` is).
                    std::optional<BorrowToken> guard;
                    for (const auto& [ownerName, ownerState] :
                         varStates) {
                        (void)ownerName;
                        for (const BorrowToken& active :
                             ownerState.activeBorrows) {
                            if (active.rootBindingIdentity ==
                                    candidate
                                        .rootBindingIdentity &&
                                active.accessPath ==
                                    candidate.accessPath &&
                                active.viewKind == "ref" &&
                                active.borrowId != 0 &&
                                !active.carrierBindingKey
                                     .empty() &&
                                !active.reservedPlace &&
                                !active.heldClaimGuard &&
                                // Only the seeded pair
                                // guard and a stored-
                                // element guard: a live
                                // Span/view guard at this
                                // place keeps its ordinary
                                // conflict with the
                                // `ref mut` view (the
                                // callee may reallocate
                                // under the Span), it is
                                // not a pair the recheck
                                // can decide exact.
                                (active.borrowId ==
                                     activeProvParamSeedBorrowId ||
                                 active.storedElementGuard)) {
                                guard = active;
                            }
                        }
                    }
                    if (!guard.has_value()) {
                        continue;
                    }
                    effectiveCandidate = *guard;
                }
                ProvParamAlias alias;
                alias.candidate = effectiveCandidate;
                alias.mutatedPlace = *inputs[m].place;
                alias.sourceInput = s;
                alias.mutatedInput = m;
                bool duplicate = false;
                for (const ProvParamAlias& existing :
                     frame.aliases) {
                    duplicate = duplicate ||
                        (existing.sourceInput == s &&
                         existing.mutatedInput == m &&
                         existing.candidate.accessPath ==
                             effectiveCandidate.accessPath &&
                         existing.mutatedPlace.accessPath ==
                             inputs[m].place->accessPath);
                }
                if (!duplicate) {
                    frame.aliases.push_back(std::move(alias));
                }
            }
        }
    }
    return frame;
}

OwnershipChecker::ProvParamCallFrame
OwnershipChecker::provParamScanClosureCall(CallExpr* call) {
    // A closure value's parameters are its `Fn` type
    // parameters; the body is unknown at the call.
    ProvParamCallFrame frame;
    if (!call) {
        return frame;
    }
    const ResolvedType calleeType = typeOfExpr(call->callee.get());
    FunctionSignature synthetic;
    for (size_t i = 0; i < call->args.size(); ++i) {
        synthetic.paramTypes.push_back(
            calleeType.name == "Fn" &&
                    i + 1 < calleeType.params.size()
                ? calleeType.params[i]
                : makeUnknownType());
    }
    return provParamScanCall(call, &synthetic, std::nullopt);
}

OwnershipChecker::ProvParamCallFrame
OwnershipChecker::provParamScanBinary(BinaryExpr* binary) {
    // An operator is an implicit method call: receiver
    // then right operand.
    ProvParamCallFrame frame;
    if (!binary) {
        return frame;
    }
    const FunctionSignature* signature =
        resolveOperatorSignature(binary);
    if (!signature) {
        return frame;
    }
    frame.isMethod = true;
    CallExpr synthetic;
    synthetic.callee = std::make_unique<MemberExpr>();
    auto* member =
        dynamic_cast<MemberExpr*>(synthetic.callee.get());
    member->object = std::unique_ptr<Expr>(binary->left.get());
    synthetic.args.push_back(
        std::unique_ptr<Expr>(binary->right.get()));
    MethodSignature method;
    method.function = *signature;
    method.receiverType = signature->receiverType.has_value()
        ? *signature->receiverType
        : typeOfExpr(binary->left.get());
    frame = provParamScanCall(&synthetic, signature, method);
    // The synthetic call borrowed the operand pointers;
    // hand ownership back before it destructs.
    (void)member->object.release();
    (void)synthetic.args.front().release();
    return frame;
}

// True when this borrow conflict only restates a
// deferred alias: the `ref mut` place against the
// closure's guard token, or the shared source place
// against the `ref mut` place. The pair check after the
// call decides; every other conflict reports as before.
bool OwnershipChecker::provParamDeferConflict(
    const BorrowToken& requested,
    const BorrowToken& active) const {
    for (const auto& frame : provParamDeferStack) {
        for (const ProvParamAlias& alias : frame) {
            const bool requestedMutated =
                requested.viewKind == "ref mut" &&
                requested.rootBindingIdentity ==
                    alias.mutatedPlace.rootBindingIdentity &&
                pathsOverlap(requested.accessPath,
                             alias.mutatedPlace.accessPath);
            const bool activeCandidate =
                active.rootBindingIdentity ==
                    alias.candidate.rootBindingIdentity &&
                active.accessPath == alias.candidate.accessPath &&
                (alias.candidate.borrowId == 0 ||
                 active.borrowId == alias.candidate.borrowId ||
                 active.carrierBindingKey ==
                     alias.candidate.carrierBindingKey);
            if (requestedMutated && activeCandidate) {
                return true;
            }
            const bool requestedSource =
                requested.viewKind != "ref mut" &&
                requested.rootBindingIdentity ==
                    alias.candidate.rootBindingIdentity &&
                pathsOverlap(requested.accessPath,
                             alias.candidate.accessPath);
            const bool activeMutated =
                active.viewKind == "ref mut" &&
                active.rootBindingIdentity ==
                    alias.mutatedPlace.rootBindingIdentity &&
                pathIsPrefix(active.accessPath,
                             alias.candidate.accessPath);
            if (requestedSource && activeMutated) {
                return true;
            }
        }
    }
    return false;
}

bool OwnershipChecker::provParamDeferMove(
    const std::string& rootName,
    const std::string& rootIdentity,
    const BorrowTokenList& activeBorrows) const {
    if (activeBorrows.empty()) {
        return false;
    }
    for (const BorrowToken& active : activeBorrows) {
        // Moving the seeded source itself when it is also
        // the owned owner (returning/storing a maker or
        // closure through `identity[T]`) transfers the
        // environment with the value. A derived result
        // (`m()`) is decided by the pair scan/frame exit,
        // not by this move.
        bool covered =
            activeProvParamSeed.has_value() &&
            activeProvParamSeed->sourceParam ==
                activeProvParamSeed->mutatedParam &&
            rootName == activeProvParamSeed->sourceParam &&
            (active.borrowId == activeProvParamSeedBorrowId ||
             active.carrierBindingKey ==
                 activeProvParamCarrierKey);
        for (const auto& frame : provParamDeferStack) {
            for (const ProvParamAlias& alias : frame) {
                if (alias.mutatedPlace.rootBindingIdentity ==
                        rootIdentity &&
                    active.rootBindingIdentity ==
                        alias.candidate.rootBindingIdentity &&
                    active.accessPath ==
                        alias.candidate.accessPath) {
                    covered = true;
                }
            }
        }
        if (!covered) {
            return false;
        }
    }
    return true;
}

} // namespace claw::frontend
