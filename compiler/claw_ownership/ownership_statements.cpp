#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/range_literal.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <unordered_set>

namespace claw::frontend {

using namespace ownership_detail;

namespace {

// Whether two tracked types differ in their Fn category tree
// (borrow View vs move Owned vs non-capturing Plain at any Fn
// node). A loop back edge that only changes the literal a
// closure slot holds still changes the next iteration's
// consume/drop decisions, so it counts as an entry difference
// for the re-validation pass.
bool fnCategoryTreeDiffers(const ResolvedType& left,
                           const ResolvedType& right) {
    if (left.name != right.name ||
        left.params.size() != right.params.size()) {
        return false;
    }
    if (left.name == "Fn" && left.category != right.category) {
        return true;
    }
    for (size_t i = 0; i < left.params.size(); ++i) {
        if (fnCategoryTreeDiffers(left.params[i], right.params[i])) {
            return true;
        }
    }
    return false;
}

// Whether joining edge's Fn categories into base's
// changes base at any Fn node (the may-borrow lattice
// View > Owned > Plain > Unknown, as in
// mergeTrackedState's joinFnCategoryTree).
bool fnCategoryJoinDiffers(const ResolvedType& base,
                           const ResolvedType& edge) {
    if (base.name != edge.name ||
        base.params.size() != edge.params.size()) {
        return false;
    }
    if (base.name == "Fn") {
        const auto rank = [](TypeCategory category) {
            switch (category) {
                case TypeCategory::View: return 3;
                case TypeCategory::Owned: return 2;
                case TypeCategory::Plain: return 1;
                default: return 0;
            }
        };
        if (rank(edge.category) > rank(base.category)) {
            return true;
        }
    }
    for (size_t i = 0; i < base.params.size(); ++i) {
        if (fnCategoryJoinDiffers(base.params[i],
                                  edge.params[i])) {
            return true;
        }
    }
    return false;
}

} // namespace

void OwnershipChecker::checkRepeatedBody(const std::function<void()>& runIteration,
                                         LoopEntry entry, bool mayRepeat) {
    // Non-const: the fused pass below rewrites each
    // entry to its after-loop value and moves the map
    // into the after state, instead of building a
    // second map with a node allocation and a key copy
    // per binding per nesting level.
    auto baseline = varStates;
    // Released-guard record as of entry: a guard released
    // inside the body must not cover an entry guard, only
    // one release had already proved dead before the loop
    // (the must-enter scan entry release). The guards are
    // shared, so the snapshot is a vector of pointers,
    // not a copy of the map and every guard's strings
    // per nesting level.
    std::vector<SharedBorrowToken>
        baselineReleasedGuards;
    baselineReleasedGuards.reserve(
        releasedLexicalGuards.size());
    for (const auto& [key, guard] : releasedLexicalGuards) {
        (void)key;
        baselineReleasedGuards.push_back(guard);
    }
    const bool baselineReachable = pathReachable;
    const size_t diagnosticsBefore = diagnostics.size();

    loopEdgeStack.emplace_back();
    ++loopDepth;
    repeatedClaimFrames.push_back(RepeatedClaimFrame{
        mayRepeat, closureBodyDepth, loopDepth,
        nextRepeatedClaimFrameId++, {}, {}});
    runIteration();
    --loopDepth;
    LoopEdgeCollector edges = std::move(loopEdgeStack.back());
    loopEdgeStack.pop_back();
    RepeatedClaimFrame repeatedClaims =
        std::move(repeatedClaimFrames.back());
    repeatedClaimFrames.pop_back();
    // A claim executed on a path that reaches this
    // body's back edge claims again on the next
    // iteration: the second `take()` panics `already
    // taken`, so the repeated claim is the same
    // CAT0202 a second live claim reports. A claim
    // whose every continuation stops or returns, a
    // claim after a `skip` guard that then stops, a
    // proven once-guard claim, and a body proven to
    // run at most once reach no back edge with the
    // claim executed and stay exact.
    if (repeatedClaims.mayRepeat &&
        entry != LoopEntry::NeverEnter &&
        baselineReachable) {
        std::vector<RepeatedClaim> repeated =
            repeatedClaims.backEdge;
        if (pathReachable) {
            for (const RepeatedClaim& claim :
                 repeatedClaims.executed) {
                if (std::find(repeated.begin(),
                              repeated.end(),
                              claim) == repeated.end()) {
                    repeated.push_back(claim);
                }
            }
        }
        for (const RepeatedClaim& claim : repeated) {
            BorrowToken token;
            token.rootName = claim.root;
            token.viewKind = "ref mut";
            token.rootBindingIdentity =
                "static:" + claim.root;
            reportError(claim.site,
                        borrowConflictMessage(token,
                                              token));
        }
    }

    // The body-end state is varStates itself until the
    // second pass replaces it; retaining a copy of every
    // binding (and an owner's whole borrow list) per
    // nesting level was pure overhead, since mergeEdge
    // below already falls back to the baseline for
    // bindings an edge does not carry.
    const auto& bodyState = varStates;
    const bool bodyReachable = pathReachable;

    // State at the top of a later iteration: first entry
    // merged with every back edge (fallthrough and
    // `skip`). Materialized only when the second pass
    // actually runs (below): copying every binding per
    // nesting level to answer entryDiffers was quadratic
    // allocation traffic, and the difference test reads
    // the merged fields directly from the edges.
    const auto mergeEdge = [&](std::unordered_map<std::string, TrackedVar>& target,
                               const std::unordered_map<std::string, TrackedVar>& edge) {
        // Merge each baseline binding's edge state (or its
        // baseline state when the edge does not carry it)
        // directly: materializing the retained map first
        // copied every TrackedVar per edge per level.
        for (auto& [name, state] : target) {
            const auto found = edge.find(name);
            // An edge that does not carry the binding
            // merges the baseline state, which is the
            // target's own entry value here: the target
            // is seeded from the baseline (restored
            // where the fused pass rewrote it).
            mergeTrackedState(
                state,
                found != edge.end() ? found->second : state);
        }
    };
    // State after the loop, by how control can actually leave.
    // The zero-iteration edge only flows out when the body may
    // be skipped; an unconditional loop leaves only through
    // `stop`, and a scan over an Array (always at least one
    // element) or a provably non-empty range/vec/string literal leaves
    // through its body edges. `loop false`
    // keeps the entry state and its body's edges are dead.
    // The after state and the entry-difference test
    // below both read every baseline binding's state on
    // the same edges (the body/skip back edges, plus
    // `stop` for the after state), so they are computed
    // in one fused pass over the baseline further down:
    // separate retain/merge/entry passes each re-hashed
    // every binding name into every edge map and copied
    // the baseline map again, per nesting level. The
    // edge roles here are exactly the old construction:
    // a may-skip loop seeds the after state from the
    // baseline and merges every exit edge, a must-enter
    // or stop-only loop retains the first exit edge and
    // merges the rest, and `loop false` keeps the entry
    // state. No exit edge at all (an unconditional loop
    // without `stop`) leaves no after state.
    using StateMap =
        std::unordered_map<std::string, TrackedVar>;
    struct EdgeRole {
        const StateMap* edge;
        bool back;
        bool after;
    };
    std::vector<EdgeRole> edgeRoles;
    bool afterSeedBaseline = false;
    if (entry == LoopEntry::NeverEnter) {
        afterSeedBaseline = true;
    } else if (entry == LoopEntry::StopOnlyExit) {
        if (bodyReachable) {
            edgeRoles.push_back({&bodyState, true, false});
        }
        for (const auto& skipState : edges.skipStates) {
            edgeRoles.push_back({&skipState, true, false});
        }
        for (const auto& stopState : edges.stopStates) {
            edgeRoles.push_back({&stopState, false, true});
        }
    } else if (entry == LoopEntry::BodyEdgesExit) {
        if (bodyReachable) {
            edgeRoles.push_back({&bodyState, true, true});
        }
        for (const auto& skipState : edges.skipStates) {
            edgeRoles.push_back({&skipState, true, true});
        }
        for (const auto& stopState : edges.stopStates) {
            edgeRoles.push_back({&stopState, false, true});
        }
    } else {
        afterSeedBaseline = true;
        if (bodyReachable) {
            edgeRoles.push_back({&bodyState, true, true});
        }
        for (const auto& skipState : edges.skipStates) {
            edgeRoles.push_back({&skipState, true, true});
        }
        for (const auto& stopState : edges.stopStates) {
            edgeRoles.push_back({&stopState, false, true});
        }
    }
    const bool hasAfterEdge = std::any_of(
        edgeRoles.begin(), edgeRoles.end(),
        [](const EdgeRole& role) { return role.after; });
    std::optional<StateMap> afterState;
    // The entry-difference test only gates the second
    // pass below; when that pass cannot run (never
    // enters, unreachable entry, or the first pass
    // already reported), computing it is wasted work
    // per nesting level.
    const bool needEntryDiffers =
        entry != LoopEntry::NeverEnter &&
        baselineReachable &&
        diagnostics.size() == diagnosticsBefore;
    bool entryDiffers = false;

    // Active borrows compare as guard identities, not as
    // a token list: rebinding a carrier in the body
    // (`s = a.span()`) mints a fresh token id for the same
    // guard (same root, path, kind, carrier, and capture
    // source), and the back-edge merge keeps both the old
    // and the new token, so the list grows on every pass
    // even though a later iteration reads exactly the
    // borrow profile the first one did. The baseline list
    // can also be shorter than the entry list for the
    // same guard: last-use release at a must-enter scan
    // entry already proved the carrier's old borrow dead
    // (the body rebinds it before any exit read), so its
    // token is gone from the owner's active list and the
    // carrier's lexical borrow was reset; the released
    // guard record (releasedLexicalGuards) still names
    // the guard the rebind recreates. Comparing lists therefore
    // re-ran every nested scan/loop body that rebinds a
    // carrier -- exponential in nesting depth (depth 12
    // took seconds, depth 16 hung `claw check`).
    //
    // The second pass only has work when a later iteration
    // may hold a guard the first did not: an entry guard
    // already named by a baseline active token or by a
    // baseline carrier's lexical borrow is the same guard
    // profile, and a guard the body kills only makes the
    // next iteration freer than the first (the lexical
    // comparison below still catches a carrier rebound to
    // a different or payload-less value). A genuinely new
    // guard (a different root, path, kind, carrier, or
    // capture source reaching the next iteration, such as
    // a closure first stored into a container in the body)
    // still differs and re-validates.
    const auto sameGuard = [](const BorrowToken& a,
                              const BorrowToken& b) {
        return a == b &&
            a.carrierBindingKey == b.carrierBindingKey &&
            a.captureSourceName == b.captureSourceName &&
            a.captureSourceBindingIdentity ==
                b.captureSourceBindingIdentity &&
            a.moveCarrierCapture == b.moveCarrierCapture &&
            a.reservedPlace == b.reservedPlace;
    };
    // Lexical guards by pointer into the baseline and
    // released-guard records; only a guard whose carrier
    // key must be filled from its binding is copied.
    // Copying every carrier's token per nesting level
    // (strings and access paths included) was quadratic
    // allocation traffic on its own. The list itself is
    // built lazily on the first candidate the baseline
    // active list does not cover: when every entry list
    // is the baseline list object unchanged (carrier
    // live through the body), building it at every
    // nesting level was the same quadratic term.
    // Owning handles: the fused pass below rewrites
    // baseline entries to after values while later
    // bindings still consult this list, so a raw
    // pointer into an entry could dangle.
    std::optional<std::vector<
        SharedBorrowToken>>
        baselineLexicalGuardsCache;
    const auto baselineLexicalGuards =
        [&]() -> const std::vector<
            SharedBorrowToken>& {
        if (!baselineLexicalGuardsCache.has_value()) {
            baselineLexicalGuardsCache.emplace();
            auto& guards = *baselineLexicalGuardsCache;
            guards.reserve(baselineReleasedGuards.size() +
                           baseline.size());
            for (const auto& guard :
                 baselineReleasedGuards) {
                guards.push_back(guard);
            }
            for (const auto& [name, state] : baseline) {
                (void)name;
                if (state.lexicalBorrow.has_value()) {
                    if (state.lexicalBorrow
                            ->carrierBindingKey.empty()) {
                        BorrowToken guard =
                            *state.lexicalBorrow;
                        guard.carrierBindingKey =
                            state.backendBindingKey;
                        guards.push_back(
                            SharedBorrowToken::make(
                                std::move(guard)));
                    } else {
                        guards.push_back(
                            state.lexicalBorrow.shared());
                    }
                }
            }
        }
        return *baselineLexicalGuardsCache;
    };
    // Coverage is a set-membership test over guard
    // identities. Scanning both lists per entry guard is
    // quadratic in the guards one owner holds (one per
    // carrier-per-level nesting), at every level; index
    // the lexical guards once and each binding's baseline
    // guards on demand, keyed on exactly the fields
    // sameGuard compares.
    struct GuardKey {
        const BorrowToken* token;
        bool operator==(const GuardKey& other) const {
            const BorrowToken& a = *token;
            const BorrowToken& b = *other.token;
            return a == b &&
                a.carrierBindingKey == b.carrierBindingKey &&
                a.captureSourceName == b.captureSourceName &&
                a.captureSourceBindingIdentity ==
                    b.captureSourceBindingIdentity &&
                a.moveCarrierCapture == b.moveCarrierCapture &&
                a.reservedPlace == b.reservedPlace;
        }
    };
    struct GuardKeyHash {
        size_t operator()(const GuardKey& key) const {
            const BorrowToken& token = *key.token;
            size_t hash = std::hash<std::string>{}(token.rootName);
            const auto mix = [&hash](size_t value) {
                hash ^= value + 0x9e3779b97f4a7c15ULL +
                    (hash << 6) + (hash >> 2);
            };
            for (const std::string& step : token.accessPath) {
                mix(std::hash<std::string>{}(step));
            }
            mix(std::hash<std::string>{}(token.viewKind));
            mix(std::hash<std::string>{}(
                token.rootBindingIdentity));
            mix(std::hash<std::string>{}(token.carrierBindingKey));
            mix(std::hash<std::string>{}(token.captureSourceName));
            mix(std::hash<std::string>{}(
                token.captureSourceBindingIdentity));
            mix(token.moveCarrierCapture ? 1 : 0);
            mix(token.reservedPlace ? 1 : 0);
            return hash;
        }
    };
    using GuardSet =
        std::unordered_set<GuardKey, GuardKeyHash>;
    const auto guardSetOf =
        [](const BorrowTokenList& guards) {
            GuardSet set;
            set.reserve(guards.size() * 2);
            guards.forEachToken(
                [&](const BorrowToken& guard) {
                    set.insert(GuardKey{&guard});
                });
            return set;
        };
    // Built lazily on the first guard the baseline list
    // itself does not cover: at carrier-per-level
    // nesting most bindings' entry list is the baseline
    // list object unchanged, and indexing every lexical
    // guard (hashing seven strings each) at every level
    // was quadratic on its own.
    std::optional<GuardSet> lexicalGuardSet;
    const auto lexicalGuards = [&]() -> const GuardSet& {
        if (!lexicalGuardSet.has_value()) {
            lexicalGuardSet.emplace();
            lexicalGuardSet->reserve(
                baselineLexicalGuards().size() * 2);
            for (const auto& guard :
                 baselineLexicalGuards()) {
                lexicalGuardSet->insert(
                    GuardKey{guard.get()});
            }
        }
        return *lexicalGuardSet;
    };
    const auto guardsCovered =
        [&](const BorrowTokenList& entryGuards,
            const BorrowTokenList& baselineGuards) {
            if (entryGuards.empty() ||
                entryGuards.sharesWith(baselineGuards)) {
                return true;
            }
            // Only entry tokens whose treap node the
            // baseline list does not share can be
            // uncovered: a shared-subtree token is a
            // baseline guard itself. At carrier-per-level
            // nesting that is the one rebind token, so
            // indexing every baseline/lexical guard into
            // hash sets per nesting level (the old path
            // whenever the lists differed) is replaced by
            // a direct scan per candidate; the indexes
            // are built only when the candidate set is
            // large (branch joins sharing little).
            std::vector<const BorrowToken*> candidates;
            entryGuards.tokensNotSharedWith(baselineGuards,
                                            candidates);
            // The lexical list size is bounded by the
            // released record plus the baseline bindings;
            // using the bound keeps the threshold test
            // from building the list it is deciding
            // whether to scan.
            if (candidates.size() *
                    (baselineGuards.size() +
                     baselineReleasedGuards.size() +
                     baseline.size()) <=
                8192) {
                for (const BorrowToken* candidate :
                     candidates) {
                    const BorrowToken& token = *candidate;
                    const bool covered =
                        baselineGuards.anyToken(
                            [&](const BorrowToken& other) {
                                return sameGuard(token, other);
                            }) ||
                        std::any_of(
                            baselineLexicalGuards().begin(),
                            baselineLexicalGuards().end(),
                            [&](const auto& other) {
                                return sameGuard(token,
                                                 *other);
                            });
                    if (!covered) {
                        return false;
                    }
                }
                return true;
            }
            const GuardSet baselineGuardSet =
                guardSetOf(baselineGuards);
            for (const BorrowToken* candidate : candidates) {
                if (!baselineGuardSet.count(
                        GuardKey{candidate}) &&
                    !lexicalGuards().count(
                        GuardKey{candidate})) {
                    return false;
                }
            }
            return true;
        };
    // The merged entry state differs from the baseline
    // exactly when some back edge's merged fields do:
    // storage joins, static-borrow and proven-independent-
    // tuple ANDs, the lexical
    // borrow survives only when every edge holds the
    // same one at an initialized join, Fn categories
    // join, and the merged guard list is covered exactly
    // when every edge's list is. Reading those off the
    // edges avoids materializing the entry map (and
    // merging every binding) at every nesting level.
    // Original entry values the fused pass rewrites,
    // kept only while the second pass may still run:
    // it seeds from the baseline, which the pass
    // rewrites in place into the after state. A binding
    // whose after value is field-for-field its entry
    // value needs no record.
    std::vector<std::pair<std::string, TrackedVar>>
        savedOriginals;
    const auto sameTrackedVar =
        [](const TrackedVar& a, const TrackedVar& b) {
            return a.type.sharesWith(b.type) &&
                a.isMutableStorage == b.isMutableStorage &&
                a.storageState == b.storageState &&
                a.activeBorrows.sharesWith(b.activeBorrows) &&
                a.lexicalBorrow.sharesWith(b.lexicalBorrow) &&
                a.backendBindingKey == b.backendBindingKey &&
                a.bindingIdentity == b.bindingIdentity &&
                a.isStaticBorrow == b.isStaticBorrow &&
                a.isClosureCapture == b.isClosureCapture &&
                a.isParameter == b.isParameter &&
                a.declaredUninitialized ==
                    b.declaredUninitialized &&
                a.definedLoopDepth == b.definedLoopDepth &&
                a.carrierInfoResolved ==
                    b.carrierInfoResolved &&
                a.hasCarrierInfo == b.hasCarrierInfo &&
                a.proofValid == b.proofValid &&
                a.proofResult == b.proofResult &&
                a.proofInnermost == b.proofInnermost &&
                a.proofContextSize == b.proofContextSize &&
                a.proofValidUntil == b.proofValidUntil &&
                a.proofGeneration == b.proofGeneration &&
                a.provenIndependentTuple ==
                    b.provenIndependentTuple &&
                a.provenWritableSpan == b.provenWritableSpan &&
                a.provenAtMostOneElement ==
                    b.provenAtMostOneElement &&
                a.provenAtMostOnePlaces ==
                    b.provenAtMostOnePlaces &&
                a.provenExactElementCounts ==
                    b.provenExactElementCounts &&
                a.knownHarmlessPlaces ==
                    b.knownHarmlessPlaces;
        };
    {
        const bool hasAfterState =
            afterSeedBaseline || hasAfterEdge;
        if (hasAfterState && needEntryDiffers) {
            // The lexical guard list reads baseline
            // lexical borrows; build it before the pass
            // rewrites entries to after values.
            (void)baselineLexicalGuards();
        }
        // Edge states for one binding, on the stack in
        // the common case (body plus a skip/stop or
        // two); a body with many exits spills.
        std::array<const TrackedVar*, 8> stackStates;
        std::vector<const TrackedVar*> heapStates;
        for (auto& [name, before] : baseline) {
            const TrackedVar** edgeStates =
                stackStates.data();
            if (edgeRoles.size() > stackStates.size()) {
                heapStates.assign(edgeRoles.size(),
                                  nullptr);
                edgeStates = heapStates.data();
            }
            for (size_t i = 0; i < edgeRoles.size(); ++i) {
                const StateMap& edge = *edgeRoles[i].edge;
                const auto found = edge.find(name);
                edgeStates[i] = found != edge.end()
                                    ? &found->second
                                    : &before;
            }
            if (needEntryDiffers && !entryDiffers) {
                StorageState mergedStorage =
                    before.storageState;
                bool staticKept = before.isStaticBorrow;
                bool tupleKept =
                    before.provenIndependentTuple;
                bool lexicalKept = true;
                bool differs = false;
                for (size_t i = 0; i < edgeRoles.size();
                     ++i) {
                    if (!edgeRoles[i].back) {
                        continue;
                    }
                    const TrackedVar& state =
                        *edgeStates[i];
                    // An edge holding the baseline binding
                    // itself (every merged field shared or
                    // equal: the common carrier-per-level
                    // case, where the body touched one
                    // binding of O(depth)) contributes no
                    // difference: the storage/static/tuple
                    // joins keep the baseline values, the
                    // lexical borrow is kept, the guard list
                    // is the baseline list, and joining a
                    // type's Fn categories into itself
                    // cannot raise any of them. Testing
                    // that directly skips the guard-coverage
                    // and Fn-tree walks per untouched
                    // binding per nesting level.
                    if (state.storageState ==
                            before.storageState &&
                        state.isStaticBorrow ==
                            before.isStaticBorrow &&
                        state.provenIndependentTuple ==
                            before.provenIndependentTuple &&
                        state.knownHarmlessPlaces ==
                            before.knownHarmlessPlaces &&
                        state.lexicalBorrow.sharesWith(
                            before.lexicalBorrow) &&
                        state.activeBorrows.sharesWith(
                            before.activeBorrows) &&
                        state.type.sharesWith(before.type)) {
                        continue;
                    }
                    mergedStorage = mergeStorageState(
                        mergedStorage, state.storageState);
                    staticKept =
                        staticKept && state.isStaticBorrow;
                    tupleKept = tupleKept &&
                        state.provenIndependentTuple;
                    lexicalKept = lexicalKept &&
                        state.lexicalBorrow ==
                            before.lexicalBorrow;
                    if (!guardsCovered(
                            state.activeBorrows,
                            before.activeBorrows) ||
                        fnCategoryJoinDiffers(before.type,
                                              state.type)) {
                        differs = true;
                        break;
                    }
                }
                const bool lexicalDiffers =
                    before.lexicalBorrow.has_value() &&
                    (!lexicalKept ||
                     mergedStorage !=
                         StorageState::Initialized);
                if (differs ||
                    mergedStorage != before.storageState ||
                    staticKept != before.isStaticBorrow ||
                    tupleKept !=
                        before.provenIndependentTuple ||
                    lexicalDiffers) {
                    entryDiffers = true;
                }
            }
            if (hasAfterState) {
                // Seed from the baseline or the first
                // exit edge, then merge the remaining
                // exit edges in order: exactly the old
                // retain-then-mergeEdge construction,
                // read off the edge states already found
                // for this binding. The result rewrites
                // the baseline entry in place; the map
                // itself becomes the after state below.
                // The untouched binding (the body changed
                // one of O(depth) bindings) reaches here
                // with every exit edge holding its entry
                // value field-for-field: materializing
                // that after value and assigning it back
                // copied the TrackedVar twice per binding
                // per nesting level for no state change,
                // so those shapes keep the entry as-is.
                // A seeded join of identical edges is
                // the identity merge except for its
                // lexical reset on a maybe-unavailable
                // slot, applied directly below.
                size_t afterCount = 0;
                const TrackedVar* onlyAfter = nullptr;
                bool allAfterSame = true;
                for (size_t i = 0; i < edgeRoles.size();
                     ++i) {
                    if (!edgeRoles[i].after) {
                        continue;
                    }
                    ++afterCount;
                    onlyAfter = edgeStates[i];
                    allAfterSame = allAfterSame &&
                        sameTrackedVar(*edgeStates[i],
                                       before);
                }
                if (allAfterSame && afterSeedBaseline) {
                    if (afterCount > 0 &&
                        before.storageState !=
                            StorageState::Initialized &&
                        before.lexicalBorrow.has_value()) {
                        if (needEntryDiffers) {
                            savedOriginals.emplace_back(
                                name, before);
                        }
                        before.lexicalBorrow.reset();
                    }
                } else if (allAfterSame &&
                           afterCount == 1) {
                    // After value is the entry itself.
                    (void)onlyAfter;
                } else {
                    std::optional<TrackedVar> afterValue;
                    if (afterSeedBaseline) {
                        afterValue = before;
                    }
                    for (size_t i = 0;
                         i < edgeRoles.size(); ++i) {
                        if (!edgeRoles[i].after) {
                            continue;
                        }
                        if (!afterValue.has_value()) {
                            afterValue = *edgeStates[i];
                        } else {
                            mergeTrackedState(
                                *afterValue,
                                *edgeStates[i]);
                        }
                    }
                    if (needEntryDiffers &&
                        !sameTrackedVar(*afterValue,
                                        before)) {
                        savedOriginals.emplace_back(
                            name, before);
                    }
                    before = std::move(*afterValue);
                }
            }
        }
        if (hasAfterState) {
            afterState = std::move(baseline);
        }
    }

    // Re-validate one iteration from the back-edge entry state. Diagnostics
    // and drop scheduling from this pass merge into the first pass: a
    // binding that only holds a value from the second iteration on (for
    // example assigned conditionally in the body) still needs its
    // conditional drop before reassignment, or the previous iteration's
    // value leaks. Borrow provenance from the first pass stays
    // authoritative. Skipping
    // it when the first pass already reported an error keeps nested loops
    // from multiplying work; the program is rejected either way.
    if (entryDiffers && entry != LoopEntry::NeverEnter && baselineReachable &&
        diagnostics.size() == diagnosticsBefore) {
        const auto savedDiagnostics = diagnostics;
        auto savedResult = ownershipResult;
        const auto savedProvenance = borrowProvenance;
        const auto savedScopeStack = scopeStack;
        const size_t savedNextBindingIdentity = nextBindingIdentity;

        // Materialize the entry state before replacing
        // varStates: bodyState aliases varStates, so
        // seeding varStates from the baseline first would
        // merge the baseline with itself and lose the
        // body back edge. When the fused pass rewrote
        // the baseline into the after state, restore the
        // saved entry values over it first.
        auto entryState =
            afterState.has_value() ? *afterState : baseline;
        for (const auto& [name, original] :
             savedOriginals) {
            entryState[name] = original;
        }
        if (bodyReachable) {
            mergeEdge(entryState, bodyState);
        }
        for (const auto& skipState : edges.skipStates) {
            mergeEdge(entryState, skipState);
        }
        varStates = std::move(entryState);
        pathReachable = baselineReachable;
        loopEdgeStack.emplace_back();
        ++loopDepth;
        runIteration();
        --loopDepth;
        loopEdgeStack.pop_back();

        std::vector<Diagnostic> fresh;
        for (size_t i = savedDiagnostics.size(); i < diagnostics.size(); ++i) {
            const auto& candidate = diagnostics[i];
            const auto duplicate = [&](const Diagnostic& other) {
                return other.message == candidate.message &&
                    other.span.line == candidate.span.line &&
                    other.span.column == candidate.span.column &&
                    other.span.length == candidate.span.length;
            };
            if (std::none_of(savedDiagnostics.begin(), savedDiagnostics.end(), duplicate) &&
                std::none_of(fresh.begin(), fresh.end(), duplicate)) {
                fresh.push_back(candidate);
            }
        }
        diagnostics = savedDiagnostics;
        diagnostics.insert(diagnostics.end(), fresh.begin(), fresh.end());
        // Union the second pass's drop scheduling into the first
        // pass's. When the passes disagree on conditionality the
        // conditional (flag-guarded) form wins: it drops exactly
        // when a value is present on either iteration.
        const auto mergeDrops = [](auto& target, const auto& source) {
            for (const auto& [key, drops] : source) {
                auto& merged = target[key];
                for (const auto& drop : drops) {
                    const auto existing = std::find_if(
                        merged.begin(), merged.end(),
                        [&](const DropAction& other) {
                            return other.name == drop.name &&
                                other.bindingKey == drop.bindingKey;
                        });
                    if (existing == merged.end()) {
                        merged.push_back(drop);
                    } else {
                        existing->conditional =
                            existing->conditional || drop.conditional;
                    }
                }
            }
        };
        mergeDrops(savedResult.dropsBeforeStmt, ownershipResult.dropsBeforeStmt);
        mergeDrops(savedResult.dropsAtBlockEnd, ownershipResult.dropsAtBlockEnd);
        for (const auto& [expr, clears] : ownershipResult.dropFlagClears) {
            auto& merged = savedResult.dropFlagClears[expr];
            for (const auto& clear : clears) {
                if (std::find_if(merged.begin(), merged.end(),
                                 [&](const DropFlagClear& other) {
                                     return other.name == clear.name &&
                                         other.bindingKey == clear.bindingKey;
                                 }) == merged.end()) {
                    merged.push_back(clear);
                }
            }
        }
        ownershipResult = savedResult;
        borrowProvenance = savedProvenance;
        scopeStack = savedScopeStack;
        nextBindingIdentity = savedNextBindingIdentity;
    }

    if (afterState.has_value()) {
        varStates = std::move(*afterState);
        pathReachable = baselineReachable;
    } else {
        // No exit edge at all (unconditional loop without
        // `stop`, or every body edge returns): what follows
        // cannot run.
        varStates = baseline;
        pathReachable = false;
    }
}
void OwnershipChecker::checkStmt(Stmt* stmt) {
    const auto guardSpan =
        onceGuardStopSpans.find(stmt);
    const bool guardPushed =
        guardSpan != onceGuardStopSpans.end() &&
        pathReachable && deadBranchDepth == 0;
    if (guardPushed) {
        onceGuardStack.push_back(OnceGuardContext{
            nextRepeatedClaimFrameId - 1,
            closureBodyDepth, guardSpan->second});
    }
    const auto popGuardSpan = [&]() {
        if (!onceGuardStack.empty() &&
            onceGuardStack.back().endStmt == stmt) {
            onceGuardStack.pop_back();
        }
    };
    if (!pathReachable) {
        popGuardSpan();
        return;
    }
    // Dataflow borrow: a carrier with no use at or after this
    // statement no longer borrows its owner (see
    // ownership_liveness.cpp for the conservative guards).
    releaseDeadLexicalBorrows(stmt);

    if (auto* bind = dynamic_cast<BindingStmt*>(stmt)) {
        checkBindingStmt(bind);
        popGuardSpan();
        return;
    }
    if (auto* assign = dynamic_cast<AssignStmt*>(stmt)) {
        checkAssignStmt(assign);
        popGuardSpan();
        return;
    }
    checkControlStmt(stmt);
    popGuardSpan();
}

} // namespace claw::frontend
