#include "claw_ownership/ownership_borrow_internal.h"
#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/range_literal.h"

#include <algorithm>
#include <iterator>
#include <unordered_set>

namespace claw::frontend {

using namespace ownership_detail;
void OwnershipChecker::checkPlaceAssignStmt(AssignStmt* assign) {

    const size_t closureFrameDepth = pendingClosureCaptureFrames.size();
    // Reserve the destination place across the value:
    // the store address (`bags[0].value = ...`, a field
    // of a `get_mut` temporary) is materialized before
    // the value exists, so mutating its owner in any
    // branch of the value (`bags.push(...)` reallocating
    // under the address, `pool.reset()` dropping the
    // payload the store then drops again) conflicts
    // exactly as the same mutation under a live carrier
    // does. A destination rooted at a carrier binding
    // (`cell.value = ...`, `view[0] = ...`) needs no
    // reservation: the carrier's own token already
    // guards the owner, and the last-use walker records
    // the target use after the value. The reservation
    // is two-phase (see BorrowToken::reservedPlace): a
    // shared transient read in the value and a disjoint
    // field mutation stay legal.
    std::optional<BorrowToken> placeGuard;
    // Compound assignment is two-phase by contract
    // (`growing[0] += grow(ref mut growing)` reloads
    // the element after the value), so only a plain
    // store reserves its destination place.
    if (assign->value && assign->op == "=") {
        if (const auto targetPath =
                resolveBorrowPath(assign->target.get());
            targetPath.has_value() &&
            !targetPath->rootBindingIdentity.empty()) {
            const auto rootIt =
                varStates.find(targetPath->rootName);
            if (rootIt != varStates.end() &&
                rootIt->second.bindingIdentity ==
                    targetPath->rootBindingIdentity &&
                !rootIt->second.type->isView() &&
                !isBorrowCarrierType(rootIt->second.type)) {
                BorrowToken guard = *targetPath;
                guard.viewKind = "ref mut";
                guard.reservedPlace = true;
                guard.borrowId = nextBorrowId++;
                guard.carrierBindingKey =
                    "$place-guard-" +
                    std::to_string(guard.borrowId);
                guard.reborrowAncestorIds.clear();
                // Pushed without the acquire conflict
                // check: a view already live over the
                // place is reported by the path-mutation
                // check after the value, exactly as
                // before; the reservation only adds the
                // conflicts the value itself creates.
                rootIt->second.activeBorrows.push_back(guard);
                placeGuard = guard;
            }
        }
    }
    // A guarded sibling stored by assign into a
    // known-harmless place retargets its guard to
    // the container before the move is checked;
    // see markAssignSiblingTransfer. The place's
    // known-harmless proof ends with this store
    // either way: the new element is not the known
    // literal.
    markAssignSiblingTransfer(assign);
    // Self-store guards live before this store: a
    // whole-field replacement below drops the closures
    // they guard, so those guards end at the store
    // (the liveness proof cannot see a kill already
    // past when exit counts as a slot use, as it does
    // for a `ref mut` parameter root). Guards the
    // stored value itself adopts are new ids and stay.
    std::unordered_set<size_t> preStoreGuardIds;
    if (assign->op == "=") {
        for (const auto& [name, state] : varStates) {
            (void)name;
            for (const BorrowToken& active :
                 state.activeBorrows) {
                if (active.selfGuard) {
                    preStoreGuardIds.insert(
                        active.borrowId);
                }
            }
        }
    }
    // A bound-result store whose result this place
    // assign keeps (`holder.old = bags.replace(...)`,
    // `bags[0] = table.insert(...)`): the guard
    // retargets to the place root once the assign
    // itself is checked, so the assign does not
    // conflict with the guard it creates and
    // consuming the root before the carrier's last
    // use still does (integrasi53 residual). Only a
    // plain owned local root qualifies; a view or
    // carrier root keeps the move conflict.
    std::string boundPlaceRoot;
    std::vector<const Expr*> boundPlaceCalls;
    if (assign->value && assign->op == "=") {
        const Expr* root = assign->target.get();
        while (root) {
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(
                        root)) {
                root = member->object.get();
            } else if (const auto* index =
                           dynamic_cast<
                               const IndexExpr*>(root)) {
                root = index->object.get();
            } else {
                break;
            }
        }
        if (const auto* ident =
                dynamic_cast<const IdentExpr*>(root)) {
            const auto rootIt =
                varStates.find(ident->name);
            if (rootIt != varStates.end() &&
                !rootIt->second.type->isView() &&
                !isBorrowCarrierType(
                    rootIt->second.type)) {
                boundPlaceRoot = ident->name;
                boundPlaceCalls =
                    registerBoundStoreTargets(
                        assign->value.get(),
                        boundPlaceRoot);
            }
        }
    }
    if (assign->value) {
        checkExpr(assign->value.get(), typeOfExpr(assign->value.get()).isOwned());
    }
    if (!boundPlaceRoot.empty()) {
        unregisterBoundStoreTargets(boundPlaceCalls,
                                    boundPlaceRoot);
    }
    // The assigned place's length proof follows the
    // value just stored (plain `=`), or ends when a
    // compound assignment grows it; aliases and
    // ultimate owners of the place update with it.
    updateAtMostOneProofForAssign(
        assign->target.get(), assign->value.get(),
        assign->op == "=");
    {
        const Expr* root = assign->target.get();
        while (root) {
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(
                        root)) {
                root = member->object.get();
            } else if (const auto* index =
                           dynamic_cast<
                               const IndexExpr*>(
                               root)) {
                root = index->object.get();
            } else if (const auto* borrow =
                           dynamic_cast<
                               const BorrowExpr*>(
                               root)) {
                root = borrow->target.get();
            } else {
                break;
            }
        }
        if (const auto* rootIdent =
                dynamic_cast<const IdentExpr*>(root)) {
            // Only the assigned place (and places
            // overlapping it) lose their
            // known-harmless proof: a disjoint
            // field/element still holds its known
            // literal, so a second sibling assign
            // there stays exact. An unparseable
            // place drops the whole proof.
            std::vector<std::string> targetPath;
            bool pathKnown = true;
            {
                std::vector<std::string> reversed;
                const Expr* node = assign->target.get();
                while (node && node != root) {
                    if (const auto* member =
                            dynamic_cast<
                                const MemberExpr*>(
                                node)) {
                        reversed.push_back(
                            member->member);
                        node = member->object.get();
                    } else if (const auto* index =
                                   dynamic_cast<
                                       const IndexExpr*>(
                                       node)) {
                        if (const auto* literal =
                                dynamic_cast<
                                    const IntExpr*>(
                                    index->index
                                        .get())) {
                            reversed.push_back(
                                "[" +
                                literal->value +
                                "]");
                        } else {
                            reversed.push_back("[]");
                        }
                        node = index->object.get();
                    } else if (const auto* borrow =
                                   dynamic_cast<
                                       const BorrowExpr*>(
                                       node)) {
                        node = borrow->target.get();
                    } else {
                        pathKnown = false;
                        break;
                    }
                }
                targetPath.assign(reversed.rbegin(),
                                  reversed.rend());
            }
            const auto eraseOverlapping =
                [&](TrackedVar& state,
                    const std::string& prefix) {
                    if (!state.knownHarmlessPlaces
                             .has_value()) {
                        return;
                    }
                    if (!pathKnown) {
                        state.knownHarmlessPlaces =
                            std::nullopt;
                        return;
                    }
                    std::vector<std::string> full;
                    for (size_t i = 0;
                         i < prefix.size();) {
                        if (prefix[i] == '.') {
                            ++i;
                            continue;
                        }
                        if (prefix.compare(i, 2,
                                           "[]") ==
                            0) {
                            full.push_back("[]");
                            i += 2;
                            continue;
                        }
                        size_t j = i;
                        while (j < prefix.size() &&
                               prefix[j] != '.' &&
                               prefix[j] != '[') {
                            ++j;
                        }
                        full.push_back(
                            prefix.substr(i, j - i));
                        i = j;
                    }
                    full.insert(full.end(),
                                targetPath.begin(),
                                targetPath.end());
                    auto& places =
                        state.knownHarmlessPlaces
                            .mut();
                    for (auto it = places.begin();
                         it != places.end();) {
                        const auto& place = *it;
                        const size_t shared =
                            std::min(place.size(),
                                     full.size());
                        bool overlap = true;
                        for (size_t i = 0;
                             i < shared; ++i) {
                            // `[]` is the
                            // every-element place: it
                            // overlaps a literal-index
                            // assign and is ended by
                            // it, while a disjoint
                            // literal index survives.
                            const bool wildcard =
                                (place[i] == "[]" ||
                                 full[i] == "[]") &&
                                place[i].size() >= 2 &&
                                full[i].size() >= 2 &&
                                place[i].front() == '[' &&
                                full[i].front() == '[';
                            if (place[i] != full[i] &&
                                !wildcard) {
                                overlap = false;
                            }
                        }
                        if (overlap) {
                            it = places.erase(it);
                        } else {
                            ++it;
                        }
                    }
                };
            // Proofs standing before this assign, per
            // ultimate root: a carrier landing below
            // may only re-record a place an
            // every-slot proof already covered, or
            // one slot's harmless assign would claim
            // every slot's element harmless.
            std::map<std::string,
                     std::set<std::vector<std::string>>>
                proofBefore;
            for (const auto& [key, name, placePath] :
                 successorUltimatePlaces(rootIdent)) {
                (void)key;
                const auto it = varStates.find(name);
                if (it != varStates.end()) {
                    if (!proofBefore.count(name) &&
                        it->second.knownHarmlessPlaces
                            .has_value()) {
                        proofBefore[name] =
                            *it->second
                                 .knownHarmlessPlaces;
                    }
                    // A slot-container ultimate
                    // (Arena/Pool/Map/Set/Queue) names
                    // its element place with the slot
                    // step the carrier derivation does
                    // not spell, so only that
                    // composition is the true place:
                    // erasing the spelled composition
                    // too would kill disjoint literal
                    // proofs (`v[0] = m; v[1] = n`
                    // through a Span, whose ultimate
                    // is the Vec itself, keeps the
                    // spelled composition only).
                    const bool slotContainer =
                        it->second.type->name == "Arena" ||
                        it->second.type->name == "Pool" ||
                        it->second.type->name == "Map" ||
                        it->second.type->name == "Set" ||
                        it->second.type->name == "Queue";
                    if (!slotContainer) {
                        eraseOverlapping(it->second,
                                         placePath);
                    }
                    // A slot carrier derivation
                    // (`get_mut`/`try_get_mut` payload)
                    // may name the container without
                    // the element step, so an assign
                    // through a field of the payload
                    // (`g.fs[1] = m`) also ends the
                    // proof at the slot-step
                    // composition (`[] fs [1]`), exactly
                    // as the assign-sibling proof and
                    // the growth-store invalidation
                    // compose it. Without this the
                    // every-element proof under the slot
                    // survived storing the guarded
                    // sibling in an Array field, and a
                    // second assign over that element
                    // (or over the whole field/slot)
                    // read it stale and dropped the
                    // sibling under its carrier's last
                    // call, while the direct and Vec
                    // forms stayed CAT0202. Only the
                    // composition the recorded places
                    // actually spell acts; a disjoint
                    // literal index keeps its proof.
                    if (slotContainer) {
                        eraseOverlapping(it->second,
                                         placePath + "[]");
                    }
                }
            }
            const auto it =
                varStates.find(rootIdent->name);
            if (it != varStates.end()) {
                eraseOverlapping(it->second, "");
                // The assigned value's own known
                // places land at the assigned place:
                // `makers[0] = vec[move || false]`
                // then `makers[0] = vec[m]` proves
                // the second old value harmless
                // exactly as the literal-initialized
                // form does. Only an exact place
                // (no every-element step) records:
                // an unnamed index names no single
                // element. Places are positive proof
                // only, so recording them into a
                // previously unknown set claims
                // nothing about any other place.
                if (assign->op == "=" && assign->value &&
                    pathKnown &&
                    std::find(targetPath.begin(),
                              targetPath.end(),
                              "[]") ==
                        targetPath.end()) {
                    std::set<std::vector<std::string>>
                        valuePlaces;
                    if (const auto* valueIdent =
                            dynamic_cast<
                                const IdentExpr*>(
                                assign->value.get())) {
                        const auto valueIt =
                            varStates.find(
                                valueIdent->name);
                        if (valueIt !=
                                varStates.end() &&
                            valueIt->second
                                .knownHarmlessPlaces
                                .has_value()) {
                            valuePlaces =
                                *valueIt->second
                                     .knownHarmlessPlaces;
                        }
                    } else if (const auto places =
                                   knownHarmlessPlacesOf(
                                       assign->value
                                           .get());
                               places.has_value()) {
                        valuePlaces = *places;
                    }
                    if (!valuePlaces.empty()) {
                        // Landing targets: the owned
                        // root itself, or every ultimate
                        // root a carrier/view root may
                        // write, at the slot-step
                        // composition (`g.fs[1] =
                        // move || true` through a slot
                        // carrier records `[] fs [1]`),
                        // so a later sibling assign at
                        // exactly that place proves its
                        // old value harmless as the
                        // literal-initialized form does.
                        // The invalidation above ended
                        // the previous proof at both
                        // compositions; recording only
                        // the spelled one would leave
                        // the harmless-then-sibling
                        // sequence a false reject.
                        std::vector<std::tuple<
                            std::string,
                            std::vector<std::string>,
                            bool>>
                            landing;
                        if (!it->second.type->isView() &&
                            !isBorrowCarrierType(
                                it->second.type)) {
                            landing.emplace_back(
                                rootIdent->name,
                                std::vector<std::string>{},
                                false);
                        } else {
                            for (const auto&
                                     [key, name,
                                      placePath] :
                                 successorUltimatePlaces(
                                     rootIdent)) {
                                (void)key;
                                const auto parsed =
                                    parseHarmlessPlacePath(
                                        placePath);
                                if (!parsed.has_value()) {
                                    continue;
                                }
                                std::vector<std::string>
                                    prefix = *parsed;
                                const auto ultimateIt =
                                    varStates.find(name);
                                if (ultimateIt !=
                                        varStates.end() &&
                                    (ultimateIt->second
                                             .type->name ==
                                         "Arena" ||
                                     ultimateIt->second
                                             .type->name ==
                                         "Pool" ||
                                     ultimateIt->second
                                             .type->name ==
                                         "Map" ||
                                     ultimateIt->second
                                             .type->name ==
                                         "Set" ||
                                     ultimateIt->second
                                             .type->name ==
                                         "Queue")) {
                                    prefix.push_back(
                                        "[]");
                                }
                                landing.emplace_back(
                                    name,
                                    std::move(prefix),
                                    true);
                            }
                        }
                        for (const auto& [name, prefix,
                                          carrierLanding] :
                             landing) {
                            const auto targetIt =
                                varStates.find(name);
                            if (targetIt ==
                                varStates.end()) {
                                continue;
                            }
                            if (!targetIt->second
                                     .knownHarmlessPlaces
                                     .has_value()) {
                                targetIt->second
                                    .knownHarmlessPlaces =
                                    std::set<std::vector<
                                        std::string>>{};
                            }
                            auto& places =
                                targetIt->second
                                    .knownHarmlessPlaces
                                    .mut();
                            for (const auto& valuePlace :
                                 valuePlaces) {
                                std::vector<std::string>
                                    landed = prefix;
                                landed.insert(
                                    landed.end(),
                                    targetPath.begin(),
                                    targetPath.end());
                                landed.insert(
                                    landed.end(),
                                    valuePlace.begin(),
                                    valuePlace.end());
                                if (carrierLanding) {
                                    // Only a place an
                                    // every-slot proof
                                    // already covered
                                    // (exact, every-
                                    // element wildcard,
                                    // or an ancestor
                                    // proof) may be
                                    // re-recorded: the
                                    // other slots still
                                    // hold their known
                                    // literal and this
                                    // slot now holds the
                                    // harmless value.
                                    bool covered = false;
                                    const auto beforeIt =
                                        proofBefore.find(
                                            name);
                                    if (beforeIt !=
                                        proofBefore.end()) {
                                        for (const auto&
                                                 proof :
                                             beforeIt
                                                 ->second) {
                                            if (proof.size() >
                                                landed
                                                    .size()) {
                                                continue;
                                            }
                                            bool matches =
                                                true;
                                            for (size_t i =
                                                     0;
                                                 i <
                                                 proof
                                                     .size();
                                                 ++i) {
                                                if (!harmlessSegmentMatches(
                                                        proof[i],
                                                        landed[i]) &&
                                                    !harmlessSegmentMatches(
                                                        landed[i],
                                                        proof[i])) {
                                                    matches =
                                                        false;
                                                    break;
                                                }
                                            }
                                            covered =
                                                covered ||
                                                matches;
                                        }
                                    }
                                    if (!covered) {
                                        continue;
                                    }
                                }
                                places.insert(
                                    std::move(landed));
                            }
                        }
                    }
                }
            }
        }
    }
    if (placeGuard.has_value()) {
        const auto rootIt = varStates.find(placeGuard->rootName);
        if (rootIt != varStates.end()) {
            auto& borrows = rootIt->second.activeBorrows;
            borrows.eraseIf([&](const BorrowToken& active) {
                        return active.borrowId ==
                            placeGuard->borrowId;
                    });
        }
    }
    if (!pathReachable) {
        return;
    }
    if (assign->value &&
        typeContainsFnDeep(typeOfExpr(assign->value.get()))) {
        // Storing a value that holds a borrow-capture
        // closure into a field or element of an outer
        // binding is the same escape as assigning it to
        // that binding: adopt the capture guard on the
        // root carrier and scope-check it there. (A direct
        // closure store is already rejected by sema; a
        // container payload is the route that slipped.)
        const Expr* root = assign->target.get();
        std::string placePath;
        while (root) {
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(root)) {
                placePath = "." + member->member + placePath;
                root = member->object.get();
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(root)) {
                placePath = "[]" + placePath;
                root = index->object.get();
            } else {
                break;
            }
        }
        if (const auto* rootIdent =
                dynamic_cast<const IdentExpr*>(root)) {
            const auto rootIt = varStates.find(rootIdent->name);
            if (rootIt != varStates.end() &&
                !rootIt->second.backendBindingKey.empty()) {
                // A store through a `ref mut` alias
                // (`r[0] = f`, `r.f = f`) guards the
                // ultimate owned root(s), not the
                // alias, exactly as the direct place
                // store guards its root.
                auto targets =
                    successorUltimatePlaces(rootIdent);
                if (targets.empty()) {
                    targets.emplace_back(
                        rootIt->second.backendBindingKey,
                        rootIdent->name, std::string{});
                }
                for (const auto& [targetKey, targetName,
                                  targetPlace] :
                     targets) {
                    // The stored closure's claim summary
                    // travels to the place, so calling
                    // `holder.f()` stamps the root exactly
                    // as calling the maker result did.
                    // Through a carrier (`row[0] = f`
                    // from `get_mut`) the place is the
                    // carrier's place in the ultimate
                    // container plus the store path.
                    const std::string totalPath =
                        targetPlace + placePath;
                    recordClaimSummary(
                        targetKey + "|" + totalPath, {},
                        claimSummaryOf(assign->value.get()));
                    // The root binding's own summary
                    // carries the place claim too, so
                    // copying the holder onward keeps it.
                    recordClaimSummary(
                        targetKey, targetName,
                        prefixedClaimSummary(
                            claimSummaryOf(
                                assign->value.get()),
                            totalPath));
                    const auto beforeIds =
                        carrierTokenIds(targetKey);
                    duplicateClosureCaptureTokens(
                        assign->value.get(), targetKey);
                    if (!dynamic_cast<IdentExpr*>(
                            assign->value.get())) {
                        acquireCarrierCandidateTokens(
                            assign->value.get(),
                            typeOfExpr(assign->value.get()),
                            targetKey, assign, 0, false);
                    }
                    tagPendingClosureCaptures(
                        targetKey, closureFrameDepth);
                    {
                        std::vector<std::string> slot;
                        bool slotKnown = true;
                        for (size_t i = 0;
                             i < totalPath.size();) {
                            if (totalPath.compare(
                                    i, 2, "[]") == 0) {
                                slot.push_back("[]");
                                i += 2;
                            } else if (totalPath[i] ==
                                       '.') {
                                size_t j = i + 1;
                                while (
                                    j < totalPath.size() &&
                                    totalPath[j] != '.' &&
                                    totalPath[j] != '[') {
                                    ++j;
                                }
                                slot.push_back(
                                    totalPath.substr(
                                        i + 1,
                                        j - i - 1));
                                i = j;
                            } else {
                                slotKnown = false;
                                break;
                            }
                        }
                        if (slotKnown) {
                            tagSelfGuardSlot(
                                targetName, targetKey,
                                slot, beforeIds);
                        }
                    }
                    const auto targetIt =
                        varStates.find(targetName);
                    if (targetIt != varStates.end()) {
                        if (const auto rootPosition =
                                findBindingPosition(
                                    targetIt->second
                                        .bindingIdentity)) {
                            checkClosureCarrierScope(
                                assign, targetKey,
                                rootPosition->first,
                                targetName,
                                targetIt->second
                                    .isParameter);
                        }
                    }
                }
            }
        }
    }

    if (assign->op == "=" &&
        !preStoreGuardIds.empty()) {
        // Whole-field replacement kill (see
        // preStoreGuardIds): erase pre-existing
        // self-store guards whose slot sits under the
        // replaced member-only path. An index target
        // replaces one element; sibling elements may
        // still hold the guarded closure, so it kills
        // nothing. A conditional replacement erases
        // only on its branch state; the join unions
        // the other branch's guard back.
        std::vector<std::string> path;
        const Expr* place = assign->target.get();
        while (const auto* member =
                   dynamic_cast<const MemberExpr*>(
                       place)) {
            path.insert(path.begin(), member->member);
            place = member->object.get();
        }
        if (const auto* root =
                dynamic_cast<const IdentExpr*>(place);
            root && !path.empty()) {
            const auto rootIt =
                varStates.find(root->name);
            if (rootIt != varStates.end()) {
                rootIt->second.activeBorrows.eraseIf(
                    [&](const BorrowToken& active) {
                        if (!active.selfGuard ||
                            !preStoreGuardIds.count(
                                active.borrowId) ||
                            !active.carrierAccessPath
                                 .has_value() ||
                            active.carrierAccessPath
                                    ->size() <
                                path.size()) {
                            return false;
                        }
                        return std::equal(
                            path.begin(), path.end(),
                            active.carrierAccessPath
                                ->begin());
                    });
            }
        }
    }

    // Path mutation conflicts with every active borrow of the target
    // except the exact carrier authorizing it: a `ref mut` view, or a
    // Span derived from one (its token kind is "ref mut" and its ancestor
    // borrows are suspended while it is the unique mutable view). A
    // Span from a shared `ref` authorizes nothing, so mutating through
    // it still conflicts with its own shared borrow.
    //
    // A store through a Span additionally needs proven mutable
    // provenance, not merely the absence of a conflicting borrow:
    // a plain `Span[T]` parameter may come from a shared borrow,
    // and copying it into a `var` moves the parameter binding, so
    // no active borrow remains to conflict with. Only a Span from
    // `ref mut`, a `ref mut Span`, or a copy of either may store.
    const auto checkPathMutation = [&](Expr* objectExpr, Expr* targetExpr) {
        const ResolvedType objectType = typeOfExpr(objectExpr);
        const auto objectPath = resolveBorrowPath(objectExpr);
        const auto targetPath = resolveBorrowPath(targetExpr);

        // The Span this store crosses, if any: the object itself
        // for `span[i] = ...`, or an inner object for a field
        // store through an element.
        Expr* spanExpr = nullptr;
        for (Expr* node = objectExpr; node;) {
            if (typeOfExpr(node).name == "Span") {
                spanExpr = node;
                break;
            }
            if (auto* indexNode = dynamic_cast<IndexExpr*>(node)) {
                node = indexNode->object.get();
            } else if (auto* memberNode = dynamic_cast<MemberExpr*>(node)) {
                node = memberNode->object.get();
            } else if (auto* borrowNode = dynamic_cast<BorrowExpr*>(node)) {
                node = borrowNode->target.get();
            } else {
                break;
            }
        }
        std::optional<BorrowToken> spanPath;
        bool spanProvenMutable = false;
        if (spanExpr) {
            const ResolvedType spanType = typeOfExpr(spanExpr);
            spanPath = resolveBorrowPath(spanExpr);
            spanProvenMutable =
                (spanType.isView() && spanType.viewKind == "ref mut") ||
                (spanPath.has_value() && spanPath->viewKind == "ref mut") ||
                exprProvenWritableSpan(spanExpr);
            if (!spanProvenMutable &&
                (dynamic_cast<CallExpr*>(spanExpr) ||
                 dynamic_cast<IdentExpr*>(spanExpr) ||
                 dynamic_cast<BorrowExpr*>(spanExpr))) {
                if (const auto source = resolveSpanReborrowSource(spanExpr)) {
                    spanProvenMutable = source->viewKind == "ref mut";
                }
            }
        }
        const auto reportUnprovenSpanStore = [&]() {
            if (spanExpr && !spanProvenMutable) {
                reportError(
                    assign,
                    "Cannot mutate through this `Span` borrow because it is not proven to be the unique mutable view. Hint: create the Span from a `ref mut` owner, or take the parameter as `ref mut Span[T]`; a plain `Span[T]` parameter may come from a shared borrow.");
            }
        };

        if (!targetPath.has_value()) {
            reportUnprovenSpanStore();
            return;
        }
        const auto it = varStates.find(targetPath->rootName);
        if (it == varStates.end() || !isBorrowRootType(it->second.type)) {
            reportUnprovenSpanStore();
            return;
        }
        BorrowToken mutationTarget = *targetPath;
        mutationTarget.viewKind = "ref mut";

        const bool authorizedCarrier = spanProvenMutable ||
            (objectPath.has_value() && objectType.isView() &&
             objectType.viewKind == "ref mut");
        std::vector<size_t> exemptBorrowIds;
        std::optional<BorrowToken> authorizingBorrow;
        if (authorizedCarrier) {
            const auto addExempt = [&](const std::optional<BorrowToken>& path) {
                if (!path.has_value()) {
                    return;
                }
                if (path->borrowId != 0) {
                    exemptBorrowIds.push_back(path->borrowId);
                }
                exemptBorrowIds.insert(
                    exemptBorrowIds.end(),
                    path->reborrowAncestorIds.begin(),
                    path->reborrowAncestorIds.end());
            };
            addExempt(objectPath);
            addExempt(spanPath);
            for (const auto& active : it->second.activeBorrows) {
                if (active.viewKind != "ref mut") {
                    continue;
                }
                if ((objectPath.has_value() && borrowPathIsPrefix(active, *objectPath)) ||
                    (spanPath.has_value() && borrowPathIsPrefix(active, *spanPath))) {
                    authorizingBorrow = active;
                    break;
                }
            }
        }

        // Tokens tagged with the Span carrier itself are
        // its provenance set (the authorizing borrow and
        // the capture guards it adopted from its source
        // carrier, e.g. a writable `Span[fn]` adopting
        // `r: ref mut Vec[fn]`'s tokens): storing through
        // the proven mutable Span is exactly what they
        // authorize, and replacing an element ends the
        // old element closure whose guard they carry. A
        // guard tagged with any other binding (a closure
        // capturing the owner or the Span) still
        // conflicts below.
        // The same authorization covers a store
        // through a `ref mut` carrier that is not a
        // Span (`fs[0] = ...` through an alias to an
        // fn-carrying field, `row[0] = ...` through
        // a Map `get_mut` payload): its capture
        // guard names the whole owner, and writing
        // through the carrier is the use that guard
        // protects against other mutation.
        std::string spanCarrierKey;
        if (authorizedCarrier && (spanExpr || objectExpr)) {
            const Expr* root = spanExpr ? spanExpr : objectExpr;
            while (root) {
                if (const auto* memberNode =
                        dynamic_cast<const MemberExpr*>(root)) {
                    root = memberNode->object.get();
                } else if (const auto* indexNode =
                               dynamic_cast<const IndexExpr*>(root)) {
                    root = indexNode->object.get();
                } else {
                    break;
                }
            }
            if (const auto* rootIdent =
                    dynamic_cast<const IdentExpr*>(root)) {
                const auto rootIt = varStates.find(rootIdent->name);
                if (rootIt != varStates.end()) {
                    spanCarrierKey =
                        rootIt->second.backendBindingKey;
                }
            }
        }
        bool reported = false;
        bool authorizingSkipped = false;
        for (const auto& active : it->second.activeBorrows) {
            if (active.borrowId != 0 &&
                std::find(exemptBorrowIds.begin(), exemptBorrowIds.end(), active.borrowId) !=
                    exemptBorrowIds.end()) {
                continue;
            }
            // The assign store itself is exempt from
            // exactly the guard it retargeted to the
            // container (see
            // siblingStoreGuardExemptions); a later
            // change of the container still
            // conflicts.
            if (siblingStoreGuardExemptions.count(
                    {assign, active.borrowId})) {
                continue;
            }
            // The guard clone adopting this store's
            // value created on the root after the
            // harmless place was marked (a second
            // sibling assign to a disjoint field):
            // it guards the element this store just
            // placed, so this store cannot stale it.
            // Pre-existing guards keep their exact
            // per-id exemption above; a guard from
            // any other store is pre-existing here
            // or was never marked harmless.
            if (active.storedElementGuard) {
                const auto harmless =
                    harmlessAssignPreexistingGuards
                        .find(assign);
                if (harmless !=
                        harmlessAssignPreexistingGuards
                            .end() &&
                    !harmless->second.count(
                        active.borrowId)) {
                    continue;
                }
            }
            if (!spanCarrierKey.empty() &&
                active.carrierBindingKey == spanCarrierKey &&
                borrowPathIsPrefix(active, mutationTarget)) {
                // A self-store guard tagged with the
                // root itself (`self.fs.push(make(ref
                // self.xs))`, carrier = the parameter
                // root) is not the carrier authorizing
                // this store: mutating the guarded
                // sibling (`self.xs[0] = 99`, `self.xs
                // = vec[99]`) stales the stored closure
                // exactly as growing it does. Only a
                // store into the guard's own slot (the
                // whole-field replacement that kills
                // it) is authorized (integrasi47
                // audit).
                const bool selfGuardSibling =
                    active.selfGuard &&
                    active.carrierAccessPath.has_value() &&
                    [&] {
                        const auto& slot =
                            *active.carrierAccessPath;
                        const auto& target =
                            mutationTarget.accessPath;
                        const size_t common = std::min(
                            slot.size(), target.size());
                        for (size_t i = 0; i < common;
                             ++i) {
                            if (slot[i] != target[i]) {
                                return true;
                            }
                        }
                        return false;
                    }();
                if (!selfGuardSibling) {
                    continue;
                }
            }
            // The source carrier's own capture guard
            // (`row` from Map `get_mut`, an fn-field
            // alias) names the whole owner and is
            // tagged with the source binding, whose
            // lexical token this store's Span/carrier
            // reborrows (its id is exempt above):
            // storing through the derived writable
            // view is the use that guard protects
            // against other mutation, exactly as the
            // clone tagged with the Span carrier is.
            if (authorizedCarrier &&
                active.viewKind == "ref" &&
                !active.carrierBindingKey.empty() &&
                borrowPathIsPrefix(active, mutationTarget)) {
                bool sourceFamily = false;
                for (const auto& [name, state] : varStates) {
                    (void)name;
                    if (state.backendBindingKey ==
                            active.carrierBindingKey &&
                        state.lexicalBorrow.has_value() &&
                        (std::find(exemptBorrowIds.begin(),
                                   exemptBorrowIds.end(),
                                   state.lexicalBorrow
                                       ->borrowId) !=
                             exemptBorrowIds.end() ||
                         // A guard clone tagged with
                         // an intermediate carrier in
                         // the derivation chain (the
                         // bound wrapper, then the
                         // pick payload, then the
                         // Span copy, integrasi63
                         // residual): its lexical
                         // token nests under an exempt
                         // ancestor, so it is the
                         // same borrow family.
                         std::any_of(
                             state.lexicalBorrow
                                 ->reborrowAncestorIds
                                 .begin(),
                             state.lexicalBorrow
                                 ->reborrowAncestorIds
                                 .end(),
                             [&](size_t ancestor) {
                                 return std::find(
                                            exemptBorrowIds
                                                .begin(),
                                            exemptBorrowIds
                                                .end(),
                                            ancestor) !=
                                     exemptBorrowIds
                                         .end();
                             }))) {
                        sourceFamily = true;
                    }
                }
                if (sourceFamily) {
                    continue;
                }
            }
            if (authorizingBorrow.has_value() && !authorizingSkipped &&
                active == *authorizingBorrow) {
                authorizingSkipped = true;
                continue;
            }
            if (borrowTokensConflict(active, mutationTarget)) {
                // One guarded element split between a
                // container place and its keeping
                // place is one danger (integrasi69
                // residual): skip a guard carrier an
                // earlier site already reported, and
                // record this report's carrier so the
                // keeping place's drop does not
                // restate it.
                if (active.storedElementGuard &&
                    !active.carrierBindingKey.empty()) {
                    if (reportedScopeGuardCarrierKeys
                            .count(active
                                       .carrierBindingKey)) {
                        continue;
                    }
                    reportedScopeGuardCarrierKeys.insert(
                        active.carrierBindingKey);
                }
                reportError(assign, pathConflictMessage(formatBorrowTarget(mutationTarget), active));
                reported = true;
                break;
            }
        }
        if (!reported) {
            reportUnprovenSpanStore();
        }
    };

    if (auto* member = dynamic_cast<MemberExpr*>(assign->target.get())) {
        if (assign->op == "=") {
            checkExpr(member->object.get(), false);
        }
        checkPathMutation(member->object.get(), assign->target.get());
    } else if (auto* index = dynamic_cast<IndexExpr*>(assign->target.get())) {
        checkPathMutation(index->object.get(), index);
    }
    if (!boundPlaceRoot.empty()) {
        applyBoundStoreTransfers(boundPlaceCalls,
                                 boundPlaceRoot);
    }
    return;
}

} // namespace claw::frontend
