#pragma once

// OwnershipChecker: the AST ownership/borrow checker. Its
// supporting value types live in ownership_types.h.
#include "claw_ownership/ownership_types.h"

namespace claw::frontend {


class OwnershipChecker {
public:
    void check(ModuleDecl* module, const SemanticAnalyzer& semantic);
    const OwnershipResult& result() const;

private:
    const SemanticAnalyzer* semantic = nullptr;
    std::unordered_map<std::string, TrackedVar> varStates;
    bool pathReachable = true;
    std::vector<ScopeFrame> scopeStack;
    OwnershipResult ownershipResult;
    std::vector<Diagnostic> diagnostics;
    // Capture branch provenance before branch-local bindings are destroyed.
    std::unordered_map<const Expr*, BorrowProvenance> borrowProvenance;
    // Transient multi-candidate guards acquired by
    // acquireView/acquireReceiverView for one call argument or
    // receiver, released by the matching release call. Keyed
    // by the argument expression; an entry exists only while
    // the guard is held across the remaining arguments.
    std::unordered_map<const Expr*, std::vector<BorrowToken>>
        transientCarrierTokens;
    size_t nextBindingIdentity = 0;
    size_t nextBorrowId = 1;
    std::vector<LoopEdgeCollector> loopEdgeStack;
    // Last-use (dataflow) borrow release, per function: the
    // textually last identifier use of each name, and the names
    // a closure body borrow-captures or otherwise mentions (a
    // borrow-captured carrier can be used whenever the closure
    // is called and its own token is the only guard, so it is
    // never released early; a move capture transfers the guard
    // to a clone token, so its original token may release).
    // Name-based on purpose: a shadowed same-name binding only
    // ever keeps a borrow alive longer.
    std::unordered_map<std::string, SourceSpan> lastUseByName;
    std::unordered_set<std::string> closureMentionedNames;
    // Flow-aware extension of the same analysis: every use of
    // a name, every plain rebind (`view = data.span()`) and
    // carrier define, and every return/stop/skip exit, in
    // walker sequence order, each with its structured context
    // (branch/loop/scan/pick/try/short-circuit/closure bodies;
    // plain blocks and `scope` are transparent). A rebind
    // kills the carrier's previous borrow, so uses after it
    // belong to the new borrow and must not keep the old one
    // alive across an owner mutation before the rebind. The
    // release proof follows the structured flow from the
    // conflicting statement: it releases only when no path
    // reads the carrier again without passing a kill of the
    // exact binding (backendBindingKey, so a shadowed
    // same-name rebind never kills the outer carrier). A
    // conditional rebind read after the join therefore never
    // releases, while rebinds in both branches, every pick
    // branch, or one branch while the other returns do. Uses
    // recorded for a name are name-based, so a shadowed use
    // after the statement only ever blocks the release.
    std::unordered_map<std::string, std::vector<CarrierLivenessEvent>> carrierEventsByName;
    std::unordered_map<std::string, CarrierNameInfo>
        carrierNameInfo;
    // Bumped by every collectLastUses: TrackedVar-cached
    // flow-proof results (below) are only reused under
    // the walker data they were proved with.
    size_t walkerGeneration = 0;
    // Set when a self-store guard token is acquired in
    // this body, so releaseDeadLexicalBorrows only scans
    // active tokens for the self-guard release in bodies
    // that have one. Cleared per body in collectLastUses.
    bool hasSelfGuardTokens = false;
    // Synthetic binding keys for this body's `ref mut`
    // parameters (`self` included), by parameter name.
    // Sema gives
    // parameters no backendBindingKey, so a store into a
    // parameter place (`self.fs.push(make(ref self.xs))`)
    // adopted no guard at all and the sibling could grow
    // under the stored closure (integrasi47 audit). The
    // parameter state and the liveness walker's events
    // for keyless parameter idents share this key, so
    // the guard, its slot uses, and its kills all name
    // the same binding. Rebuilt per body in checkFnDecl.
    std::unordered_map<std::string, std::string>
        paramBindingKeys;
    std::vector<CarrierExitEvent> carrierExits;
    FlatMemoMap<const void*, CarrierContextInfo> carrierContexts;
    FlatMemoMap<const void*, CarrierAltGroup> carrierAltGroups;
    FlatMemoMap<const Stmt*, size_t> stmtSequence;
    FlatMemoMap<const Stmt*, CarrierContextChain> stmtContext;
    // Memoized structured-segment transforms of the flow
    // proof, keyed by carrier binding key, sequence range,
    // and innermost context. A segment transform depends
    // only on those, so the body segment of each nesting
    // level is evaluated once per carrier however many
    // statements ask the proof from inside it; without
    // this, crossing every repeat level re-evaluated its
    // body segment per statement per carrier (quartic in
    // nesting depth). Same clearing/save-restore as
    // the walker data.
    std::unordered_map<std::string, FlowCarrierCache>
        flowSegmentCache;
    // Segment transforms for ranges holding none of the
    // queried carrier's events: those depend only on the
    // exit stream and the structured contexts, not on
    // the carrier, so every carrier shares one cache
    // (keyed by raw sequence range).
    // Without sharing, each of depth carriers evaluated
    // the body segment of each of depth nesting levels
    // that contain no event of its own. Same
    // clearing/save-restore as flowSegmentCache.
    FlatMemoMap<FlowSegmentKey, FlowSegmentCacheEntry,
                FlowSegmentKeyHash>
        flowSharedSegmentCache;
    // Scratch context-prefix stack reused by every flow
    // proof query (the proof never re-enters release, so
    // one buffer serves all queries) and the memoized
    // chain-fails-closed answer per innermost context:
    // copying the O(depth) context chain into a fresh
    // vector and re-hashing every context on it per
    // proof query was a quadratic term of its own at
    // carrier-per-level nesting. The memo is cleared
    // with the walker data in collectLastUses; a chain
    // is the unique structured path to its innermost
    // context, so that id keys the whole chain.
    std::vector<const void*> flowPrefixScratch;
    FlatMemoMap<const void*, bool> flowChainFailsClosed;
    // Lexical guards last-use release has already ended,
    // by carrier binding key. Release resets the carrier's
    // lexical borrow, so without this record a loop/scan
    // body that rebinds the carrier to the same guard
    // looks like it creates a brand-new guard on every
    // pass and the second-pass check re-runs nested bodies
    // exponentially. The record only ever names a guard
    // the release proof proved dead on every path from
    // the release point (no read before a kill), so an
    // entry guard matching it is the same profile the
    // carrier held before release. Cleared per function
    // in collectLastUses. Values are shared so a
    // loop/scan entry can snapshot the record as a
    // vector of pointers: copying the whole map (a node
    // and a token's strings per guard) at every nesting
    // level was quadratic allocation traffic, and a
    // guard overwritten inside the body must not cover
    // an entry guard, which the shared snapshot keeps
    // exact where a pointer into the map would not.
    std::unordered_map<
        std::string,
        SharedBorrowToken>
        releasedLexicalGuards;
    // Names with a use that may let the value escape the
    // binding's own last use (stored, returned, captured, or
    // handed to a call that may keep it). Only consulted for
    // borrow-capture closure carriers: their capture borrows
    // release at the closure binding's last use exactly like a
    // `ref` carrier, but only while every use is a direct call
    // or a call argument that cannot keep the closure (or a
    // copy/call result whose new binding adopts the capture
    // tokens). An escaping use keeps the capture borrow lexical.
    std::unordered_set<std::string> escapingUseNames;
    // Names used in a loop condition. The condition re-evaluates
    // before every iteration, but its use event sits textually
    // before the body, so the flow proof starting inside the
    // body cannot see it: a carrier defined outside the loop
    // whose name appears in any loop condition never releases
    // inside a loop body. Name-based, like the other guards.
    std::unordered_set<std::string> loopConditionUseNames;
    // Borrow ids of the capture tokens each closure expression
    // currently being checked acquired, one frame per closure.
    // A binding/assignment whose value creates the closure tags
    // those tokens with its own binding key, which is what
    // makes the closure binding the borrow carrier. The frame
    // records borrow vs `move` captures: a borrow-capture
    // literal consumed transiently by a call (immediate call,
    // argument to a call whose result carries no borrow and
    // no closure) ends its capture borrow at that call, while
    // a `move` closure may be stored by the callee, so its
    // guard travels with the stored value instead.
    struct PendingClosureCaptureFrame {
        std::vector<size_t> borrowIds;
        bool isMove = false;
    };
    std::vector<PendingClosureCaptureFrame>
        pendingClosureCaptureFrames;
    // Maker/result aggregate transfer: moving a maker
    // binding into the same tuple/shape literal as a
    // derived closure that borrows its environment
    // (`val p = (m, f)`, `return Pair { m: m, f: f }`) is
    // a transfer of the environment alongside its
    // borrower, not a change or drop, so the move does
    // not conflict with the derived guard. The guard
    // tokens are saved here and adoptClosureValue
    // retargets their root to the adopting aggregate
    // (`aggregate:<carrier key>`), so separating the
    // pair afterwards (destructure, field extraction)
    // stays rejected by name and the source freezes
    // until the aggregate's last use.
    std::unordered_set<const Expr*> aggregateTransferIdents;
    std::vector<BorrowToken> pendingAggregateTransferTokens;
    // Self-referential guard paths adopted for a binding
    // whose tracked state does not exist yet (a maker
    // result binding): carrier key -> paths inside the
    // binding its stored closure may borrow. Applied by
    // defineTrackedVar once the binding identity exists.
    std::unordered_map<std::string,
                       std::set<std::vector<std::string>>>
        pendingSelfGuardPaths;
    // Self-store guard tokens retargeted by a whole-root
    // move into a binding whose tracked state does not
    // exist yet (`var h2 = h`): carrier key -> tokens
    // with root/slot/access paths already spelled for
    // the new root, identity filled by defineTrackedVar.
    std::unordered_map<std::string,
                       std::vector<BorrowToken>>
        pendingSelfGuardTokens;
    void markAggregateTransfers(
        const std::vector<Expr*>& elements);
    // Plain maker move (`val m2 = m` / `m2 = m`) or wrap
    // of a guarded heap-stable element into an aggregate
    // literal binding (`val holder = Some(m)`,
    // `Holder { m: m }`, `Anchor.new(m)`, `(m, 1)`,
    // `[m]`, or an `if`/`pick` branch tail of those
    // forms, including a one-branch bound-result store
    // whose other branch keeps the element in the
    // handed-back literal) while a derived result
    // closure still borrows the element: the move
    // transfers the element to the new binding
    // exactly as the
    // aggregate transfer does, and the derived guard
    // retargets to that binding, so
    // consuming/assigning/returning it while the result
    // lives still conflicts and the source releases at
    // the result's last use. A target in a narrower
    // scope than the carrier qualifies only outside a
    // loop, with exitScope rejecting a carrier used
    // after the target drops. Marked before the value
    // is checked (the consume conflict is exempted
    // through aggregateTransferIdents), applied once
    // the target binding state exists.
    struct PlainMakerTransfer {
        BorrowToken token;
        std::string targetName;
    };
    std::vector<PlainMakerTransfer>
        pendingPlainMakerTransfers;
    void markPlainMakerTransfer(Expr* value,
                                const std::string& targetName,
                                size_t targetDepth,
                                bool targetIsParameter);
    void applyPlainMakerTransfers(
        const std::string& targetName);
    // Sequential container store of a guarded element
    // (`makers.push(m)` before `f`'s last call, then
    // `results.push(f)`): the element is not dropped or
    // changed, it moves into a container, so each shared
    // guard token on the element retargets its root to
    // the container binding (see
    // BorrowToken::storedElementGuard) and the move
    // itself is exempted through
    // aggregateTransferIdents. Only a heap-stable element
    // type (Fn/Anchor/String/Vec/Queue/Map/Set/Arena)
    // whose move cannot stale a captured view and a
    // keeping store qualify: growth `push`/`alloc` keep
    // the element in the container outright, `try_push`
    // keeps it there or hands it back in the bound
    // result binding, and `Map.insert`/`replace` keep
    // it there and hand the replaced old element out
    // in the bound result, so the guard retargets to
    // both places (pendingBoundStoreTransfers, applied
    // when the result binding is defined). The
    // container is a proven local
    // place (an inner-scope container only outside a
    // loop, with exitScope rejecting a carrier used
    // after the container drops) or a direct parameter
    // container whose carrier provably does not escape
    // this frame; anything else keeps the conflict.
    void markStoredSiblingTransfer(CallExpr* call,
                                   Expr* arg);
    // Collect the guarded elements an aggregate
    // literal value moves (the sibling itself, or
    // nested in a shape/tuple/array/Map/Set literal,
    // a one-payload wrapper, or an `if`/`pick` branch
    // tail of those forms; a bound-result store tail
    // is a leaf the store mechanism retargets):
    // false when the value shape leaves that grammar
    // (a call result, a projection, a capturing
    // closure leaf, a Map/Set literal whose keys are
    // not proven distinct literals), so the store
    // keeps the ordinary move conflict.
    bool collectGuardedElements(
        Expr* value, std::vector<Expr*>& guarded);
    // A proven keeping store of a maker whose derived
    // carrier's last use already passed
    // (`println(f()); val kept = makers.try_push(m)`,
    // integrasi59 residual): no live guard remains to
    // retarget, so no storedSiblingExemptions entry
    // was recorded and the plain-`fn` provenance pair
    // check rejected the store conservatively, where
    // the same store with the carrier still alive was
    // exact. Record the exemption for every maker
    // ident the aggregate grammar moves with no live
    // borrow: the store keeps it in the container or
    // hands it back to the keeping context, exactly
    // as the retargeted form proves. A maker with a
    // live borrow is the retarget path's, never this
    // one's, so a dangerous store under a live
    // carrier keeps its conflict.
    void recordNoGuardStoreExemptions(
        const Expr* call, Expr* arg,
        const IdentExpr* containerRoot,
        bool literalKeeping = true);
    // Shared core of every keeping sibling store: the
    // guarded element `arg` moves into the place rooted
    // at `targetRoot` and stays there (or lands in the
    // bound result of `boundCall` when `boundResult`),
    // so its guards retarget to that root. Returns
    // false, changing nothing, when any guard or the
    // container shape does not qualify.
    bool retargetSiblingGuards(
        Expr* arg, const IdentExpr* targetRoot,
        bool boundResult, const Expr* storeCall,
        const void* exemptNode = nullptr,
        const std::string& boundTargetName = "",
        const std::vector<std::string>& targetPath =
            {});
    // Assign store of a guarded sibling into a place
    // whose old element is known harmless
    // (`makers[0] = m`, `bag.f = m`, `v[0] = m` through
    // a writable Span over a known local): the old
    // element drops nothing the carrier could borrow,
    // and the sibling stays in the container, so the
    // guard retargets exactly as a growth store's.
    // An unknown old element (a parameter container, a
    // replaced element) keeps the move conflict.
    bool markAssignSiblingTransfer(AssignStmt* assign);
    // The value itself is a known harmless element: a
    // non-capturing closure / scalar literal, or a
    // binding whose known-harmless places name the
    // whole value. Anything else is unknown.
    bool valueKnownHarmless(const Expr* value) const;
    // Evaluation of this expression may call user
    // code (a closure literal's body does not run;
    // a one-payload wrapper constructor runs no
    // user code beyond its argument).
    bool harmlessExprMayCall(const Expr* expr) const;
    // A growth store (`push`/`try_push`/`alloc`/
    // `try_alloc`, Map/Set `insert`, `replace`) into a
    // known place: existing element places survive
    // (growth drops nothing), the every-element `[]`
    // proof survives only when the stored element is
    // known harmless, and an argument/receiver
    // evaluation that may call user code ends the
    // whole proof exactly as any other mutating call.
    void recordGrowthStoreHarmless(CallExpr* call);
    // A write-through assign through a carrier binding
    // (`g = value` from `try_get_mut`/`get_mut`) ends
    // the ultimate place's known-harmless proof for
    // the replaced element, unless the new value is
    // itself known harmless.
    void eraseHarmlessCarrierAssignPlace(
        AssignStmt* assign);
    // Helper store of a guarded sibling: a local
    // callee whose body provably stores the argument
    // into a `ref mut` parameter place (or its own
    // field) on every path and never drops, extracts,
    // or escapes it (`stash(m, ref mut makers)`, the
    // branch/compute/f-string/println neighbours and
    // the bound-result store returning its result,
    // integrasi60 residual), so the guard retargets
    // to the caller's container place. Returns that
    // proven target root, so a bound-result store
    // nested in the argument
    // (`stash_old(bags.replace(...), ref mut olds)`)
    // registers the same keeping place a direct
    // `olds.push(bags.replace(...))` does
    // (integrasi56 audit). A helper that may
    // pop/drop/return the element, a store on only
    // some paths, and an imported/dispatch callee
    // with no body proof keep the move conflict.
    struct HelperStoreProof {
        size_t targetParam = 0;
        std::vector<std::string> path;
        // The helper's result may hand the incoming
        // element back (`return kept.try_push(bag)`)
        // or the replaced old element out (`return
        // table.insert(1, bag)`): the caller context
        // then decides exactly as the direct
        // bound-result store's does.
        bool handBackIncoming = false;
        bool handBackOld = false;
        // The handed-back element is instead kept in
        // this `ref mut` parameter place (`holder =
        // kept.try_push(bag)`): the caller's place
        // holds it, so no caller result context
        // decides it and the guard clones there.
        std::optional<size_t> paramPlaceParam;
        // Another element is also stored into a
        // parameter place beside the value store
        // (integrasi62 audit): the target's exact
        // count effect is then not the value
        // store's own, and a bound old element the
        // helper hands back is not proven harmless
        // by a proven-empty target.
        bool countUnproven = false;
        // Parameter places that must hold at least
        // one element at the call for the store to
        // run on every path: the store sits in a
        // scan over that `ref Vec` parameter place,
        // which may run zero times on an empty
        // container (integrasi63 residual). The
        // proof is conditional until the caller
        // discharges each precondition from its
        // exact-count proof
        // (helperProofPreconditionsHold); an
        // undischarged precondition keeps the
        // ordinary conflict exactly as the
        // unconditional proof's absence did.
        std::vector<std::pair<size_t,
                              std::vector<std::string>>>
            nonemptyPreconditions;
    };
    // Whether every nonempty precondition of a
    // helper-store/extraction proof is discharged
    // at this call: the argument place's exact
    // count is proven at least one, and no other
    // input mentions that place's root (another
    // argument evaluated around it could empty
    // the container before the helper runs).
    bool helperProofPreconditionsHold(
        const HelperStoreProof& proof,
        const std::vector<Expr*>& inputs,
        const Expr* callKey = nullptr) const;
    // Nonempty-precondition discharge decided at
    // call entry, keyed by call/input/path: the
    // exact-count update at the start of the call
    // check clears a `ref mut` precondition
    // place's count (the helper may mutate it),
    // so later decisions for the same call (the
    // sibling-transfer mark) read the entry
    // verdict instead of the cleared count. The
    // count update re-decides it on every check
    // of the call node (a loop second pass reads
    // the merged state).
    mutable std::map<
        std::tuple<const Expr*, size_t,
                   std::vector<std::string>>,
        bool>
        preconditionDischargeCache;
    struct HelperStoreProofWalker;
    std::optional<HelperStoreProof> proveHelperStore(
        FnDecl* fn, size_t valueIndex) const;
    std::optional<HelperStoreProof>
    proveHelperStoreInner(
        FnDecl* fn, size_t valueIndex, int depth,
        std::set<std::pair<const FnDecl*, size_t>>&
            visiting) const;
    // A helper whose every return path extracts from
    // one `ref mut` parameter place and hands the
    // element back intact (`return kept.pop()`):
    // the bound extraction through a helper.
    std::optional<HelperStoreProof>
    proveHelperExtraction(FnDecl* fn) const;
    std::optional<HelperStoreProof>
    proveHelperExtractionInner(
        FnDecl* fn, int depth,
        std::set<const FnDecl*>& visiting) const;
    std::optional<HelperStoreProof> proveHelperBody(
        FnDecl* fn, const std::string& valueName,
        bool extractionMode, int depth,
        std::set<std::pair<const FnDecl*, size_t>>&
            visitingStore,
        std::set<const FnDecl*>& visitingExtraction) const;
    // Proof caches: a body proof depends only on the
    // declaration, never on the call-site state.
    mutable std::map<std::pair<const FnDecl*, size_t>,
                     std::optional<HelperStoreProof>>
        helperStoreProofCache;
    mutable std::map<const FnDecl*,
                     std::optional<HelperStoreProof>>
        helperExtractionProofCache;
    // A harmless helper-body side expression beside
    // the store (integrasi60 residual): the
    // integrasi59 harmless grammar plus a plain-`fn`
    // call whose arguments are side expressions
    // (`return compute()`, `compute(kept.len() as
    // Int32)`), an f-string of side parts, a
    // `println`/`print` of a side argument, and an
    // `if`/`pick` expression whose branch tails are
    // side expressions. It mentions neither the
    // stored value (except as a header read's
    // receiver) nor the pending bound result, and
    // takes no borrow argument, so it cannot reach
    // the container through a capture or an alias
    // parameter. The proven target is scanned
    // separately (header reads only).
    bool harmlessHelperSideExpr(
        const Expr* expr, const std::string& valueName,
        const std::string& boundResultName,
        const std::set<std::string>* sideClosures =
            nullptr) const;
    struct HelperTransfer {
        std::string rootName;
        size_t targetInput = 0;
        bool handBackIncoming = false;
        bool handBackOld = false;
        std::optional<size_t> paramPlaceParam;
    };
    std::optional<HelperTransfer>
    markHelperSiblingTransfer(CallExpr* call,
                              Expr* arg);
    // Whether this call is a proven bound-result
    // helper store or extraction helper, so a
    // keeping context registers it exactly as a
    // direct bound-result store (collectBoundStoreCalls).
    bool helperCallHandsBack(CallExpr* call) const;
    // Target input expressions of a proven
    // bound-result store or extraction helper: the
    // result hands an element out of that place, so
    // it does not borrow the place itself exactly
    // as a direct pop/insert result does not borrow
    // its receiver (integrasi60 residual).
    std::vector<Expr*> provenHandBackTargetExprs(
        CallExpr* call) const;
    // A direct extraction (`bags.pop()`,
    // `table.remove(ref key)`) or extraction helper
    // whose result a keeping context holds: exempt
    // the receiver/target mutation from the stored
    // guards and clone them onto the keeping place
    // (integrasi60 residual). A discard or consuming
    // context registers nothing and keeps the
    // ordinary extracting conflict.
    void markExtractionTransfer(CallExpr* call);
    // Stored-element guards on a container root (and
    // its ultimate roots), plus every token id a
    // keeping mutation of that root is exempt from:
    // the guards themselves and the adopted carrier
    // tokens a proven helper store parked on the
    // root for the same carrier (integrasi60
    // residual: a second keeping insert after a
    // helper insert conflicted with the adopted
    // token where the direct form is exact).
    // Collect the stored-element guards on `rootName`
    // (and its ultimate roots) whose guarded place
    // overlaps `placePath` inside the root (empty =
    // the whole root): a guard on a disjoint field
    // container is neither cloned nor exempted by an
    // extraction or store at this place
    // (integrasi62 residual).
    void collectStoredGuardExemptions(
        const std::string& rootName,
        std::vector<BorrowToken>& cloneGuards,
        std::vector<size_t>& exemptIds,
        const std::vector<std::string>& placePath =
            {});
    // Known-harmless places of a literal value (see
    // TrackedVar::knownHarmlessPlaces), or nullopt
    // when the value's elements are not all known.
    std::optional<std::set<std::vector<std::string>>>
    knownHarmlessPlacesOf(const Expr* value) const;
    struct BoundStoreTransfer {
        const Expr* call = nullptr;
        std::vector<BorrowToken> guards;
        std::string targetName;
        // Extraction container root, when the
        // transfer is a keeping extraction: an
        // emptying extraction also releases the
        // result's provenance borrow of the
        // container at apply time.
        std::string containerRoot;
    };
    std::vector<BoundStoreTransfer> pendingBoundStoreTransfers;
    void applyBoundStoreTransfers(const Expr* value,
                               const std::string& targetName);
    void applyBoundStoreTransfers(
        const std::vector<const Expr*>& calls,
        const std::string& targetName);
    // Bound-result store calls (`try_push`,
    // `Map.insert`, `replace`) whose result a keeping
    // context holds, registered only while that
    // context's value is checked: the enclosing
    // bind/assign directly, through an aggregate
    // literal (`val olds = vec[bags.replace(...)]`,
    // `val holder = Holder { old: bags.replace(...) }`),
    // or through an `if`/`pick` branch tail value
    // (`val old = if c { bags.replace(...) } else
    // { ... }`), a place assign
    // (`holder.old = bags.replace(...)`), or a
    // keeping store argument
    // (`olds.push(bags.replace(...))`), a proven
    // helper store argument
    // (`stash_old(bags.replace(...), ref mut olds)`,
    // integrasi56 audit), or nested in another
    // keeping bound-result store's value argument
    // (`bags.replace(1, bags.replace(0, ...))` bound
    // to a keeping place, integrasi56 audit), or a
    // return value (`return bags.replace(0, Bag {
    // fs: vec[m] })`, integrasi57 residual): the
    // handed-back element leaves with the caller and
    // the carrier's last use in this frame precedes
    // the return, so the guard retargets to the
    // container alone and no keeping binding in this
    // frame takes the clone. The guard retargets to
    // the container and to the keeping place, so
    // consuming either before the carrier's last use
    // conflicts. A pick scrutinee, consuming
    // argument, or dropped temporary keeps the
    // ordinary move conflict: the handed-back
    // element would drop before the carrier's last
    // use there (integrasi53 residual).
    std::unordered_map<const Expr*, std::string>
        boundStoreTargets;
    void collectBoundStoreCalls(
        Expr* value,
        std::vector<const Expr*>& calls);
    std::vector<const Expr*> registerBoundStoreTargets(
        Expr* value, const std::string& targetName);
    void unregisterBoundStoreTargets(
        const std::vector<const Expr*>& calls,
        const std::string& targetName);
    // Calls whose exact-count proof (recorded by
    // updateAtMostOneProofForCall before the call is
    // checked, erased and re-decided on every check
    // of the same node so a loop second pass never
    // reads a stale proof) shows a keeping
    // extraction empties its container, or a bound
    // insert/replace hands back a proven-harmless
    // old element (`None` from a proven-empty Map,
    // a known-harmless replaced element): the
    // container guard then transfers to the keeping
    // place alone, or no guard clones onto the
    // result place, so dropping/reassigning the
    // empty container or assigning over the result
    // stays exact while the carrier lives
    // (integrasi61 residual).
    std::unordered_set<const Expr*>
        emptyingExtractionCalls;
    std::unordered_set<const Expr*>
        boundResultOldHarmlessCalls;
    // Bound-result stores in the return value being
    // checked (integrasi57 residual): registered
    // against a sentinel target no binding can name,
    // so the store retargets its guard to the
    // container and the pending keeping-place clone
    // is discarded with the return -- the handed-back
    // element is the caller's, and a carrier that
    // also travels in the returned value still
    // escapes through checkReturnClosureEscape,
    // which skips exactly these calls' receivers
    // (the container stays in this frame; only the
    // handed-back element and the stored argument
    // move). Active only while that return value is
    // checked and escape-checked.
    std::unordered_set<const Expr*>
        returnBoundStoreCalls;
    std::vector<const Expr*> registerReturnBoundStores(
        Expr* value);
    void unregisterReturnBoundStores(
        const std::vector<const Expr*>& calls);
    // >0 while acquiring the deferred receiver borrow of
    // a growth store (`push`/`alloc`): that borrow is
    // exempt from stored-element guards on the receiver
    // (growth copies element headers, drops nothing),
    // never from a real view/Span borrow.
    int growthStoreDepth = 0;
    // >0 while acquiring the receiver borrow of an
    // extracting builtin (`pop`/`remove`/`replace`/
    // `reset`): it drops a stored element, so it
    // conflicts with a stored-element guard on the
    // receiver even when the carrier encoding names
    // the receiver borrow shared (a Map `get_mut`
    // payload token is shared-kind, its writability
    // proven separately, so the plain kind conflict
    // never fired and popping a guarded sibling
    // through the carrier dropped its environment
    // under the carrier's last call). The guard a
    // bound-result store itself retargeted stays
    // exempt through boundStoreGuardExemptIds.
    int extractingReceiverDepth = 0;
    // Borrow ids of stored-element guards retargeted
    // to a container by a bound-result store
    // (`Map.insert`/`replace`) whose deferred receiver
    // borrow has not been acquired yet: that receiver
    // borrow is exempt from exactly those guards (the
    // store keeps the element and hands the old one
    // to the bound result the guard also retargets
    // to). A guard an earlier store left on the
    // container is exempt only node-scoped, through
    // siblingStoreGuardExemptions, for a second
    // bound-result store whose keeping place also
    // takes that guard. Cleared when the enclosing
    // call finishes acquiring its receiver.
    std::unordered_set<size_t> boundStoreGuardExemptIds;
    // Keeping stores whose element guard retargeted to
    // the container (or whose maker had no live guard
    // left to retarget, integrasi59 residual), keyed
    // by (call, element identity, container identity):
    // the plain-`fn` provenance pair check for that
    // call must not re-report the alias the store
    // already decided exactly (the element is stored
    // or handed back to the keeping context, not
    // changed or dropped).
    std::set<std::tuple<const Expr*, std::string,
                        std::string>>
        storedSiblingExemptions;
    // (call, element name) pairs whose carrier
    // argument already reported its move conflict at
    // the argument (`drop_maker(m, ref mut makers)`
    // while `f` borrows `m`): the provenance pair
    // check for that call must not report the same
    // drop a second time (integrasi60 residual).
    std::set<std::pair<const Expr*, std::string>>
        provParamReportedConflicts;
    // Stored-element guards retargeted by an assign or
    // helper store, keyed by (store node, borrow id):
    // that very store (the assign's place mutation, the
    // `ref mut` container argument) must not conflict
    // with the guard it just retargeted to the
    // container, exactly as a growth store's receiver
    // borrow does not. Keyed to the one AST node, so a
    // later change or drop of the container still
    // conflicts with the guard.
    std::set<std::pair<const void*, size_t>>
        siblingStoreGuardExemptions;
    // Guarded helper calls whose store proof
    // failed (integrasi64 residual, order-free
    // since integrasi65 residual): when the
    // helper body itself reports an ownership
    // error on the value parameter (a closure
    // capturing the stored value beside the
    // store, a `skip` after the store
    // re-entering it), the guarded call-site
    // conflict on the call line is the same
    // danger restated, so the final diagnostic
    // list keeps the body diagnostic alone.
    // Candidates are recorded at the call and
    // decided after every declaration is
    // checked, so a helper defined after its
    // caller dedups exactly as one defined
    // before it. The body error still rejects
    // the program; nothing is admitted by the
    // dedup.
    // (call line, value parameter name) pairs,
    // deduplicated by the set itself.
    std::set<std::pair<size_t, std::string>>
        diagnosedHelperCalls;
    // A known-harmless assign store (`bag.g = n` after
    // `bag.f = m`) and the stored-element guard ids
    // already on its root when the store was marked:
    // adopting the stored value clones its guard onto
    // the root after marking, and that clone (a guard
    // id absent from this set, for this assign node
    // only) must not conflict with the very store that
    // created it -- the replaced element is the known
    // harmless literal, exactly the disjoint-place
    // argument the pre-existing guards are exempt by.
    // Re-marking the same assign (a loop second pass
    // where the place is no longer harmless) erases
    // the entry, so a stale proof never exempts.
    std::unordered_map<const void*,
                       std::unordered_set<size_t>>
        harmlessAssignPreexistingGuards;
    // Proven-independent tuple elements (see
    // TrackedVar::provenIndependentTuple): a literal
    // whose elements do not derive from or share a
    // sibling, a call to a local declaration (or a
    // recorded closure literal) whose every return path
    // yields such a tuple, a proven tuple binding, or a
    // branch merge of those.
    bool tupleValueProvenIndependent(const Expr* value) const;
    bool tupleElementsProvenIndependent(
        const std::vector<Expr*>& elements) const;
    bool callReturnsProvenIndependentTuple(
        const CallExpr* call) const;
    // Every return path of this body yields a tuple
    // whose closure elements are proven independent
    // (relations tracked through local bindings; a
    // forwarding call recurses into its local body,
    // `visited` breaks recursion conservatively).
    bool tupleReturnBodyProvenIndependent(
        const std::vector<std::string>& params,
        const Expr* bodyExpr, const BlockStmt* bodyBlock,
        std::set<std::string>& visited) const;
    // Closure literals bound in this body whose result
    // tuple is proven independent, by name; any other
    // definition of the name poisons the entry.
    std::unordered_map<std::string, bool>
        closurePairIndependentByName;
    void recordClosurePairIndependent(
        const std::string& name, const Expr* value);
    // Proven writable plain-`Span` returns (see
    // FunctionSignature::viewReturnProvenWritableSpan):
    // a call to a local declaration whose every return
    // path derives the Span from a unique mutable
    // source, an imported declaration whose exported
    // signature carries the proof, or a recorded closure
    // literal with the same body proof, or a contract
    // dispatch spelled `-> ref mut Span[T]`
    // (2026-12-27, option A), whose implementations
    // owe exactly that body proof. A shared-source
    // Span, a plain contract dispatch, and a foreign
    // call stay unproven and read-only.
    bool callReturnsProvenWritableSpan(
        const CallExpr* call) const;
    bool spanReturnBodyProvenWritable(
        const std::vector<
            std::pair<std::string, std::string>>& params,
        const Expr* bodyExpr, const BlockStmt* bodyBlock,
        std::set<std::string>& visited) const;
    // Identities of local declarations proven above,
    // computed once per module so the last-use walker
    // tracks a writable-Span successor alias exactly as
    // the checker tags its guard.
    std::unordered_set<std::string>
        writableSpanIdentities;
    void computeWritableSpanIdentities();
    std::unordered_map<std::string, bool>
        closureWritableSpanByName;
    void recordClosureWritableSpan(
        const std::string& name, const Expr* value);
    // Whether this expression's plain-Span value is
    // proven writable at this point (see
    // TrackedVar::provenWritableSpan).
    bool exprProvenWritableSpan(const Expr* expr) const;
    // Recursion guard for the writable-Span body proof
    // (a forwarding declaration that calls itself is
    // unproven on the recursive path).
    mutable std::set<std::string>
        writableSpanAnalysisStack;
    void markSelfGuardedTransfer(
        Expr* value,
        const std::string& adoptedCarrierKey = {});
    bool consumeAggregateTransfer(const Expr* ident);
    // Stamp a fn-deep aggregate binding with a self guard
    // (`envguard:<key>`, plus `aggregate:<key>` for a
    // tuple with two closure elements): extracting a
    // closure element copies its handle while the
    // environment stays owned by the aggregate, so
    // transferring the copy out (consume/return/store)
    // would drop the environment under the aggregate.
    void stampAggregateEnvGuard(const std::string& name,
                                const std::string& key,
                                const ResolvedType& type);
    // >0 while checking a value transferred directly to a
    // call argument / return / assignment target, where a
    // closure field/index extraction copy must not escape
    // its aggregate.
    int fnExtractionTransferDepth = 0;
    void rejectFnExtractionTransfer(const Expr* expr,
                                    const Expr* object);
    // Source borrow ids whose closure-capture clone guard has
    // ended (transient call consumption, carrier rebind kill,
    // scope-exit release). A carrier captured by a closure
    // keeps its own token for direct uses; once every clone
    // guarding the closure's life has ended -- or a clone is
    // still active and guards the owner itself -- the
    // carrier's token may release at its direct last use
    // instead of staying lexical for the whole scope.
    std::unordered_set<size_t> endedCaptureSourceIds;
    // What is proven about the owned environment a closure
    // carrier binding may hold, by backend binding key. A
    // borrow/static/plain/carrier-only literal proves no
    // owned environment, so a call result does not root at
    // the closure slot and rebinding it stays legal; a move
    // capture of owned storage may return a view into the
    // environment, so the result also borrows the slot
    // itself. Parameters, payloads, and fields are Unknown:
    // the slot root is added conservatively in acquire, but
    // the candidate set stays unproven for merges. Updates
    // are monotonic (a rebind never proves a slot that may
    // have held an owned environment on another path).
    enum class ClosureEnvKnowledge {
        Unknown,
        ProvenNoEnv,
        ProvenEnvMay,
    };
    std::unordered_map<std::string, ClosureEnvKnowledge>
        closureEnvKnowledgeByKey;
    ClosureEnvKnowledge closureEnvKnowledgeOf(
        const Expr* expr) const;
    // Static Pool claims a closure binding's call result is
    // proven to carry, by binding key: the literal's every
    // return path forwards a claim of a named static root
    // (`|| claim()`), so a call result guards that root
    // exactly as a direct `claim()` result does. Provenance
    // that cannot be proven this way is never guessed: the
    // binding key lands in the unknown set instead and its
    // call results keep unknown provenance (a `fn`
    // parameter, a literal returning a capture/parameter
    // view, a rebind from an unproven source).
    std::unordered_map<std::string, std::vector<BorrowToken>>
        closureReturnClaimsByKey;
    std::unordered_set<std::string> closureReturnClaimUnknownKeys;
    std::optional<std::vector<BorrowToken>>
    closureReturnStaticClaims(const Expr* source) const;
    // Per-declaration summaries of this module, computed
    // by a fixpoint over the bodies before checking, and
    // the declarations themselves for instantiation
    // rechecks (a callee whose `fn` parameter is handed a
    // proven claiming closure is rechecked with that
    // summary seeded, so two live claims through the
    // parameter conflict at `check`).
    std::unordered_map<std::string, FnClaimSummary>
        fnClaimSummaries;
    // Per-declaration claim event summary: what calling
    // the declaration claims at depth 1, symbolic in
    // its inputs (concrete roots, parameter
    // dependencies with recorded invocation arguments,
    // bound-dispatch terms). Composing it at a call
    // site is what makes a closure whose body calls a
    // helper that invokes a parameter closure
    // (`|| apply(|| claim_len())`) name the root in
    // its own summary instead of proving no claim.
    std::unordered_map<std::string, FnClaimSummary>
        fnClaimEventSummaries;
    std::unordered_map<
        std::string, std::map<size_t, FnClaimSummary>>
        fnStoreClaimSummaries;
    std::unordered_map<std::string, FnDecl*>
        fnDeclsByIdentity;
    // Binding summaries by backend binding key (a place
    // summary keys on root key + "|" + path), by name for
    // the function being checked (parameters have no
    // binding key), and the seed a recheck hands the next
    // checkFnDecl.
    std::unordered_map<std::string, FnClaimSummary>
        claimSummaryByKey;
    std::unordered_set<std::string> claimSummaryUnknownKeys;
    std::unordered_map<std::string, FnClaimSummary>
        claimSummaryByName;
    // Pre-store receiver summary of an `insert`/`replace`
    // call in the borrow-check walk: the old value it
    // hands back claims what the container held before
    // the store, not the union with the new element.
    std::unordered_map<const CallExpr*, FnClaimSummary>
        claimOldValueSummary;
    std::unordered_map<std::string, FnClaimSummary>
        pendingParamClaimSeed;
    // Static roots each parameter's actual argument
    // already holds claimed (a `pool.take()` handle, a
    // `claim()` result, a carrier of one), seeded by a
    // recheck as a guard token on that parameter: a
    // claim through another parameter (or a direct
    // take) while the handle parameter is still live
    // then conflicts at `check`, and a claim after the
    // handle's last use releases exactly as a local
    // handle's does.
    std::unordered_map<std::string, std::set<std::string>>
        pendingParamHeldClaimSeed;
    std::unordered_set<std::string> claimRecheckVisited;
    // Declarations whose body may claim a static root
    // (directly, through a parameter closure, or through
    // a bound dispatch): a generic instantiation or a
    // call while the caller holds a claim live rechecks
    // exactly those bodies, never every generic call.
    std::unordered_set<std::string> fnMayClaim;
    // Concrete static roots each local declaration may
    // claim when called, whatever its return type: a
    // scalar-returning claimer (`claim_len()`) claims
    // exactly as a handle-returning one does, and a
    // closure whose body calls it inherits the root at
    // depth 1 in its summary. Fixpoint beside fnMayClaim.
    std::unordered_map<std::string, std::set<std::string>>
        fnClaimRoots;
    std::unordered_set<std::string> fnClaimRootsUnknown;
    // Seeds a recheck hands the next checkFnDecl: the
    // concrete type bindings of a generic instantiation
    // (so a bound dispatch in the body resolves to the
    // one admitted implementation) and the static roots
    // the caller already holds live (so a claim inside
    // the callee conflicts with them at `check`).
    std::unordered_map<std::string, ResolvedType>
        pendingTypeBindingSeed;
    std::unordered_map<std::string, ResolvedType>
        claimTypeBindings;
    std::set<std::string> pendingLiveClaimRoots;
    // Implicit fn provenance through a plain `fn`
    // parameter (integration batch 34): when one call
    // input carries a closure borrowing an owner another
    // input may change, the alias is recorded before the
    // arguments evaluate. Borrow conflicts that only
    // restate that alias (the `ref mut` place against the
    // closure's guard token, the shared source place
    // against the `ref mut` place) are deferred to the
    // pair check after the call, which rechecks a local
    // callee body with the alias seeded as a guard token
    // (exact last-use/branch/field behavior), applies an
    // imported callee's proven conflict pairs, and
    // rejects conservatively when neither is available.
    // A mutation during argument evaluation is never
    // deferred: only the two borrow acquisitions above.
    struct ProvParamAlias {
        // Candidate owner token of the source input.
        BorrowToken candidate;
        // Place token of the changeable input.
        BorrowToken mutatedPlace;
        size_t sourceInput = 0;
        size_t mutatedInput = 0;
    };
    std::vector<std::vector<ProvParamAlias>> provParamDeferStack;
    // Seed a pair recheck hands the next checkFnDecl: the
    // source parameter guards the mutated parameter's
    // owner at the relative path, exactly as if the
    // closure had captured that place in this frame.
    struct ProvParamSeed {
        std::string sourceParam;
        std::string mutatedParam;
        std::vector<std::string> relativePath;
        ResolvedType sourceType;
        ResolvedType mutatedType;
        bool mutatedOwned = false;
        // The caller uses the source value after the
        // call: any change of the owner inside the body
        // conflicts, even after the body's last use.
        bool mutationAny = false;
    };
    std::optional<ProvParamSeed> pendingProvParamSeed;
    // The seed active in the body being checked, for the
    // owned-parameter drop-escape check at frame exit.
    std::optional<ProvParamSeed> activeProvParamSeed;
    std::string activeProvParamCarrierKey;
    size_t activeProvParamSeedBorrowId = 0;
    std::unordered_set<std::string> provParamRecheckVisited;
    size_t provParamRecheckCount = 0;
    FnClaimSummary claimSummaryOf(const Expr* expr) const;
    FnClaimSummary claimSummaryIn(const Expr* expr,
                                  const ClaimEnv& env,
                                  size_t depth) const;
    std::optional<std::set<std::string>> viewClaimsIn(
        const Expr* expr, const ClaimEnv& env,
        size_t depth) const;
    void claimEnvBlock(const BlockStmt* block, ClaimEnv& env,
                       std::vector<FnClaimSummary>& returns,
                       size_t depth,
                       bool closureReturns = false,
                       bool tailIsReturn = true) const;
    // Record builtin container stores (`push`/`insert`/
    // `alloc`/`replace` and their `try_` forms) anywhere
    // inside an expression into the receiver place's env
    // summary, under the element path: a maker that
    // builds a Queue/Vec/Map/Pool by storing a claiming
    // closure and returns the container exports the
    // element claim, exactly as a literal does.
    void claimEnvStoresIn(const Expr* expr, ClaimEnv& env,
                          size_t depth) const;
    // The same store recording for the borrow-check walk:
    // union the stored summary into the receiver root
    // binding's recorded summary at its place path, so a
    // later extraction from that binding stamps the root.
    void recordClaimContainerStore(const CallExpr* call);
    // A helper storing a maker into a `ref mut` container
    // input: union its proven store claim summary into
    // the caller's container place, so extraction from
    // that container stamps the root exactly as a direct
    // push does.
    void recordCallStoreClaimEffects(const CallExpr* call);
    std::optional<std::map<size_t, FnClaimSummary>>
    storeClaimSummariesForSignature(
        const FunctionSignature* sig) const;
    // Summary of the claim obtaining `expr`'s value
    // makes, spelled at depth 1: the summary a closure
    // returning this value carries. Concrete roots, a
    // parameter dependency when the claim flows through
    // an input closure, and dispatch terms all travel;
    // unknown provenance poisons.
    FnClaimSummary claimEventSummaryIn(
        const Expr* expr, const ClaimEnv& env,
        size_t depth) const;
    // Claim event of the implicit invocation this
    // expression itself performs, if any: a custom
    // operator method (`a + b`, `a == b`, `a < b`),
    // the Show conversion of an f-string part, the
    // Hash/Equal calls a Set/Map literal or a
    // Set/Map search/store builtin makes on its key
    // type, and a derived/builtin `show`/`hash`/
    // `equal` call. Subexpression events are not
    // included; walkers union those separately.
    // Integrasi44 audit: these sites claimed a static
    // Pool beside a live handle and panicked
    // `already taken`, because only explicit calls
    // carried a claim event.
    FnClaimSummary implicitClaimEventSummaryIn(
        const Expr* expr, const ClaimEnv& env,
        size_t depth) const;
    // Reject an implicit invocation (above) whose
    // resolved claim roots collide with a claim the
    // caller already holds live across it, exactly
    // as a closure/bound-dispatch call is rejected.
    void checkImplicitClaimExpr(
        Expr* expr,
        const std::vector<const Expr*>& inputs);
    // Exclusive root tokens for the claim obtaining
    // `expr`'s value makes, resolved at this
    // instantiation: a bound dispatch whose admitted
    // implementation claims a static Pool stamps that
    // root on the result exactly as a direct claim
    // does, instead of proving no owner from the
    // contract signature alone.
    std::vector<BorrowToken> claimEventStaticTokens(
        const Expr* expr) const;
    // The summary a call to this signature returns:
    // the local fixpoint's, or the nested summary an
    // imported signature carries from its export walk.
    std::optional<FnClaimSummary> claimSummaryForSignature(
        const FunctionSignature* sig) const;
    std::vector<FnClaimSummary> claimCallInputs(
        const CallExpr* call,
        const std::optional<MethodSignature>& methodSignature,
        const ClaimEnv& env, size_t depth) const;
    // Resolve bound-dispatch terms in a summary to the
    // one admitted implementation's summary at this
    // instantiation. A term whose receiver is still
    // generic stays symbolic; a concrete receiver with
    // no unique proven implementation poisons the
    // summary instead of guessing a root.
    FnClaimSummary resolveClaimDispatches(
        FnClaimSummary summary, int depth = 0) const;
    // Type bindings of one call, from the signature's
    // parameter/receiver patterns against the actual
    // argument types (explicit type arguments first).
    std::unordered_map<std::string, ResolvedType>
    claimCallTypeBindings(
        const CallExpr* call, const FunctionSignature* sig,
        const std::optional<MethodSignature>& methodSignature)
        const;
    void recordClaimSummary(const std::string& key,
                            const std::string& name,
                            const FnClaimSummary& summary);
    void computeFnClaimSummaries(ModuleDecl* module);
    // Static roots the value of `expr` already holds
    // claimed when it is handed over: a take handle, a
    // claim-function result, a carrier/container of
    // one, a binding guarding one. A claiming closure
    // value holds nothing yet (its claim happens when
    // called), so it contributes no root here.
    std::set<std::string> heldClaimRootsOf(
        const Expr* expr) const;
    // Static roots the caller holds live across this
    // call, excluding a root whose only live token is
    // the carrier of an argument binding at its last
    // use in this call: that claim moves into the
    // callee as the parameter's held claim, whose
    // liveness inside the body decides, instead of
    // staying live for the whole call by fiat.
    std::set<std::string> liveClaimRootsForCall(
        const CallExpr* call,
        const std::vector<const Expr*>& inputs) const;
    void maybeRecheckClaimInstantiation(
        CallExpr* call, const FunctionSignature* signature,
        const std::optional<MethodSignature>& methodSignature);
    // An imported callee's claim effects (its body is in
    // another module, so no recheck is possible): two
    // simultaneously live claims of one root inside it,
    // or one claim while the caller holds that root
    // live, reject CAT0202 at the call.
    void checkClosureClaimCall(CallExpr* call);
    // A static claim inside a loop/scan body that may
    // run again claims the same root on the next
    // iteration, where `take()` panics `already
    // taken`: the claim event is recorded on every
    // enclosing repeated-body frame, and a frame
    // reports it CAT0202 only when a path that
    // executed the claim reaches the frame's back
    // edge (fallthrough or `skip`), so a claim whose
    // every continuation stops/returns, a claim after
    // a `skip` guard that then stops, and a claim
    // under a proven once-guard (a Bool flag declared
    // false outside the body, set true unconditionally
    // in the guarded branch, and never reset or handed
    // out mutably anywhere in the function) stay
    // exact. A body proven to run at most once (a
    // scan over a proven at-most-one-element iterable,
    // a `loop false`) records nothing. A symbolic or
    // unknown event records only its concrete roots:
    // in a definition check a parameter closure and a
    // builtin call both carry unknown summaries, so
    // unknown itself cannot be the recorded claim
    // without rejecting every harmless loop call; the
    // instantiation recheck composes the dependency
    // with the actual closure and records there.
    struct RepeatedClaim {
        const Expr* site = nullptr;
        std::string root;
        bool operator==(
            const RepeatedClaim& other) const {
            return site == other.site &&
                root == other.root;
        }
    };
    struct RepeatedClaimFrame {
        bool mayRepeat = false;
        size_t closureDepth = 0;
        size_t loopDepth = 0;
        size_t id = 0;
        // Claims executed on some path reaching the
        // current point of this body (branch joins
        // union the flowing branches).
        std::vector<RepeatedClaim> executed;
        // Claims executed on a path that reached this
        // frame's back edge.
        std::vector<RepeatedClaim> backEdge;
    };
    std::vector<RepeatedClaimFrame> repeatedClaimFrames;
    size_t nextRepeatedClaimFrameId = 1;
    // Once-guard contexts active at the current point:
    // claims record on frames pushed after the guard
    // was entered (a nested loop inside the guard can
    // still repeat), never on the frames the guard
    // itself sits inside.
    struct OnceGuardContext {
        size_t frameWatermark = 0;
        size_t closureDepth = 0;
        // Guard-stop span end: the context pops after
        // this statement is checked. Null for a
        // then-block guard, popped by its branch walk.
        const Stmt* endStmt = nullptr;
    };
    std::vector<OnceGuardContext> onceGuardStack;
    // Then-blocks proven once-guards in the function
    // being checked (see computeOnceGuardBlocks), and
    // guard-stop spans (`if done { stop } ... done =
    // true`) keyed by their first statement, ending at
    // the last statement of their block: everything
    // after the guard in that block runs only on the
    // first entry.
    std::unordered_set<const BlockStmt*>
        onceGuardBlocks;
    std::unordered_map<const Stmt*, const Stmt*>
        onceGuardStopSpans;
    // Loop bodies proven to run at most once by a
    // flag condition (`var go = true; loop go { ...
    // go = false }`, no skip before the assignment).
    std::unordered_set<const BlockStmt*>
        onceGuardLoopBodies;
    void computeOnceGuardBlocks(FnDecl* fn);
    void recordRepeatedClaim(const Expr* expr);
    void recordRepeatedClaimEvent(
        const Expr* expr,
        const FnClaimSummary& event);
    // A `skip` reaches the innermost frame's back
    // edge with the claims executed on its path.
    void recordRepeatedSkip();
    using RepeatedExecutedSnapshot =
        std::map<size_t, std::vector<RepeatedClaim>>;
    RepeatedExecutedSnapshot
    snapshotRepeatedExecuted() const;
    void restoreRepeatedExecuted(
        const RepeatedExecutedSnapshot& snapshot);
    void mergeRepeatedExecuted(
        const std::vector<RepeatedExecutedSnapshot>&
            flowing);
    // True when `expr`'s value is proven to hold at
    // most one element (see TrackedVar).
    bool provenAtMostOneElement(const Expr* expr) const;
    // Places inside `expr`'s value proven at most one
    // element (empty path = the value itself).
    std::set<std::vector<std::string>>
    provenAtMostOnePlacesOf(const Expr* expr) const;
    // Length-proof maintenance for one call: growth
    // at a place ends its proof (through aliases,
    // fields, indexes, and helper `ref mut` hand-offs
    // alike), shrinking keeps it, clear/reset prove
    // the place empty, and a user method or helper
    // receiving a place mutably ends the proof at and
    // under it.
    void updateAtMostOneProofForCall(CallExpr* call);
    // A plain/compound assignment to a place: the
    // assigned value's proven places land at the
    // place (plain `=` only); a compound assignment
    // ends the proof at the place it grows.
    void updateAtMostOneProofForAssign(
        const Expr* target, const Expr* value,
        bool plainAssign);
    // The exact element count `expr`'s value is
    // proven to hold (a collection literal/default
    // of known length, or a binding whose counted
    // stores/extractions kept the proof), or
    // nullopt when it is not proven.
    std::optional<size_t> provenExactCountOf(
        const Expr* expr) const;
    // Exact element counts of every proven place
    // inside `expr`'s value (empty path = the value
    // itself, a field name = that field container).
    std::map<std::vector<std::string>, size_t>
    provenExactCountsOf(const Expr* expr) const;
    void checkClaimEffects(
        CallExpr* call, const FunctionSignature* signature,
        const std::optional<MethodSignature>& methodSignature);
    // Plain-`fn` parameter provenance pairs
    // (ownership_provparam.cpp): record the alias inputs
    // of one call before its arguments evaluate (the
    // returned frame is pushed for deferral and handed
    // back to the pair check), decide every alias after
    // the call, and answer whether one borrow conflict
    // is exactly a deferred alias restated.
    struct ProvParamCallFrame {
        std::vector<ProvParamAlias> aliases;
        std::vector<Expr*> inputs;
        std::vector<ResolvedType> inputTypes;
        std::vector<ResolvedType> paramTypes;
        bool isMethod = false;
    };
    ProvParamCallFrame provParamScanCall(
        CallExpr* call, const FunctionSignature* signature,
        const std::optional<MethodSignature>& methodSignature);
    ProvParamCallFrame provParamScanClosureCall(CallExpr* call);
    ProvParamCallFrame provParamScanBinary(BinaryExpr* binary);
    void provParamCheckCall(
        CallExpr* call, const FunctionSignature* signature,
        const std::optional<MethodSignature>& methodSignature,
        const ProvParamCallFrame& frame);
    void provParamCheckClosureCall(
        CallExpr* call, const ProvParamCallFrame& frame);
    void provParamCheckBinary(
        BinaryExpr* binary, const ProvParamCallFrame& frame);
    bool provParamDeferConflict(const BorrowToken& requested,
                                const BorrowToken& active) const;
    bool provParamDeferMove(
        const std::string& rootName,
        const std::string& rootIdentity,
        const BorrowTokenList& activeBorrows) const;
    // Candidate owners of a closure literal: its carrier
    // captures plus the owners its returned value may
    // borrow (a maker literal `move || make_len(ref
    // text)` carries `text` provenance at depth two).
    std::optional<std::vector<BorrowToken>>
    closureLiteralCandidates(ClosureExpr* closure, int depth) const;
    // Seed the active pair alias into the parameters of
    // the body checkFnDecl just entered, and check the
    // owned-parameter drop against an escaping source
    // before the frame exits.
    void provParamSeedParameters(FnDecl* fn);
    void provParamCheckFrameExit(FnDecl* fn);
    bool provParamRecheck(
        FnDecl* callee, const FunctionSignature* sig,
        const ProvParamAlias& alias,
        const ProvParamCallFrame& frame,
        const std::unordered_map<std::string, ResolvedType>&
            bindings,
        bool mutationAny = false);
    bool provParamSummaryConflict(
        const FunctionSignature* sig,
        const ProvParamAlias& alias,
        bool sourceUsedAfter = false) const;
    bool provParamSourceUsedAfter(
        const AstNode* call,
        const ProvParamCallFrame& frame,
        const ProvParamAlias& alias) const;
    // Capture tokens whose owner binding left its scope before
    // any carrier adopted the closure (a branch-local owner
    // whose container value flows out of an `if`/`pick`
    // expression): the token would vanish with the owner's
    // state, laundering the escape. Kept with the owner's
    // scope depth so the adopting binding's scope check and
    // the return check still see it.
    std::vector<std::pair<BorrowToken, size_t>> orphanedCaptureTokens;
    // Static Pool declarations of the module being checked, by
    // name. A static has no local binding, so each function
    // seeds a root state for it (outside every scope frame, so
    // no drop is ever scheduled for it): `pool.take()` then
    // mints a real `ref mut` borrow token rooted at the static,
    // and a second live handle conflicts at `check` exactly as
    // the MIR gate rejects it at build. Shadowing the name with
    // a parameter or local restores the seeded state on scope
    // exit through the usual previous-state record.
    std::unordered_map<std::string, ResolvedType> staticPoolTypes;
    // Module being checked, for static Pool root identities
    // (`static:<module>::<name>`): the same identity the
    // return-equation claim names, so a direct `take()` and
    // a forwarded claim of one root conflict, while two
    // modules' same-named statics stay distinct roots.
    std::string moduleName;
    size_t loopDepth = 0;
    // Depth inside a closure literal body being checked.
    // A static claim in the body happens at invocation,
    // not at creation, so a handle live in the outer
    // frame at creation does not seed the body's claim
    // rechecks: storing the claimer and dropping it
    // uncalled (`alloc` then `reset`), or calling it
    // after the handle's last use, is exact, and every
    // invocation site still checks the claim against
    // the roots live there.
    size_t closureBodyDepth = 0;
    // Depth inside a branch a literal condition proves
    // dead (`if false { ... }`, `loop false { ... }`).
    // Only a reserved destination-place conflict is
    // suppressed there: the reservation exists for the
    // store after the value, and a mutation on a path that
    // never runs cannot invalidate its address, so the
    // dead-branch form stays legal exactly as the last-use
    // release proof already treats it. Every other borrow
    // conflict in a dead branch still reports, as before.
    size_t deadBranchDepth = 0;
    // The synthetic capture-use expression has no AST node MIR
    // lowering could key a flag clear on; the closure expression
    // itself carries that record instead.
    bool inSyntheticCaptureCheck = false;

    void reportError(const std::string& msg);
    void reportError(const SourceSpan& span, const std::string& msg);
    // Explicit-code form for the contract obligations
    // ownership proves (the `ref mut Span[T]` contract
    // derivation is a contract mismatch, CAT0109, not a
    // borrow conflict guessed from the message text).
    void reportError(const SourceSpan& span, const std::string& msg,
                     const std::string& code);
    void reportError(const AstNode* node, const std::string& msg);
    void reportError(const SourceSpan& span, const std::string& msg, const std::string& primaryLabel, const std::vector<DiagnosticLabel>& secondaryLabels);
    std::optional<SourceSpan> borrowOrigin(const BorrowToken& token) const;
    void checkDecl(Decl* decl);
    void checkFnDecl(FnDecl* fn);
    void checkStmt(Stmt* stmt);
    // Per-statement-kind halves of checkStmt, split out in
    // the i49 modular lane (ownership_binding_statements.cpp,
    // ownership_assign_statements.cpp,
    // ownership_place_assign_statements.cpp,
    // ownership_control_statements.cpp).
    void checkBindingStmt(BindingStmt* bind);
    void checkAssignStmt(AssignStmt* assign);
    // True when the target is a plain ident and the assign
    // is fully checked; false falls through to the place
    // (member/index target) phase.
    bool checkIdentAssignStmt(AssignStmt* assign);
    void checkPlaceAssignStmt(AssignStmt* assign);
    void checkControlStmt(Stmt* stmt);
    // Collect lastUseByName / closureMentionedNames for one
    // function body (ownership_liveness.cpp).
    void collectLastUses(const BlockStmt* body);
    // Release lexical borrows whose carrier binding has no use
    // at or after `stmt`, or that no structured path from
    // `stmt` reads again before a rebind/define kill of the
    // exact binding (borrow spec is dataflow; the lexical
    // scope end is only the fallback). Conservative guards:
    // closure-mentioned names whose capture clone neither
    // guards the owner nor has ended, carriers defined outside the
    // current repeating body, and tokens shared with another
    // live binding (pick/try carrier inheritance) never release
    // early. Branch joins union active borrows, so a release on
    // one path cannot hide a borrow still live on another.
    void releaseDeadLexicalBorrows(const Stmt* stmt);
    // Borrow-capture closure carriers (ownership_borrows.cpp):
    // tag the capture tokens created since `frameDepth` with
    // `carrierKey`; duplicate the capture tokens of every
    // closure binding mentioned in `source` onto `carrierKey`
    // (a copy or a call result that may return the closure);
    // drop every capture token tagged `carrierKey` (a rebind
    // kills the previous closure's captures).
    void tagPendingClosureCaptures(const std::string& carrierKey,
                                   size_t frameDepth);
    void duplicateClosureCaptureTokens(
        const Expr* source, const std::string& carrierKey,
        const std::string& carrierName = {});
    // Name the exact slot a just-stored closure landed
    // in on the guard tokens this store adopted
    // (`h.fs[0] = make(ref h.xs)`, `v[0] = ...` through
    // a Span over `h.fs`, `h.fs.push(...)`): tokens
    // newly tagged with the root carrier, guarding a
    // disjoint sibling path of the same root, become
    // self-guards with that slot, so the liveness
    // phase releases them after the slot's last use
    // (call-then-push in the same frame, exactly as a
    // summary `arm` store releases in the caller).
    // `beforeIds` are the borrow ids already tagged
    // with the carrier before this store: an older
    // guard may name a different slot and is never
    // retagged.
    void tagSelfGuardSlot(
        const std::string& rootName,
        const std::string& rootKey,
        const std::vector<std::string>& slot,
        const std::unordered_set<size_t>& beforeIds);
    std::unordered_set<size_t> carrierTokenIds(
        const std::string& carrierKey) const;
    // The tracked local owned roots a store successor place
    // ultimately writes into, as (binding key, name) pairs:
    // the root itself for an owned place, or every owned
    // root a `ref mut` alias binding may point at (a direct
    // borrow, an alias of an alias, a branch alias naming
    // two containers), resolved through the alias's active
    // `ref mut` tokens. Empty when any possible target is a
    // parameter/static/unknown place this frame cannot
    // release a guard on, so the store stays escaping.
    std::vector<std::pair<std::string, std::string>>
    successorUltimateRoots(const IdentExpr* rootIdent) const;
    // The same ultimate roots with the claim place path
    // of the successor inside each root (`.fs`, `[]`):
    // a store through a Span/get_mut carrier lands at
    // that place of the ultimate container, and
    // recording its claim summary at the carrier (or
    // at the root with no path) lost/misplaced it so
    // extraction through the container never saw it
    // (integrasi43 audit).
    std::vector<std::tuple<std::string, std::string,
                           std::string>>
    successorUltimatePlaces(const IdentExpr* rootIdent) const;
    void releaseClosureCaptureTokens(const std::string& carrierKey);
    // Record the source ids a set of ending capture tokens
    // was cloned from, so last-use release can tell the
    // captured carrier's own token is no longer the only
    // guard on its owner.
    void noteCaptureTokensEnded(
        const std::vector<BorrowToken>& tokens);
    // End the capture borrows of borrow-capture closure
    // literals created since `frameDepth`: the call that
    // consumed them transiently has finished and its result
    // carries no borrow and no closure, so no later call can
    // read through their captures. `move` frames stay: the
    // callee may have stored that closure.
    void releaseTransientBorrowCaptures(size_t frameDepth);
    // One binding/assignment receiving a closure value: clone
    // the source closure bindings' capture tokens, kill the
    // carrier's previous captures (a rebind), then tag the
    // captures a closure literal in the value created. Cloning
    // before the kill keeps `f = stash(f)` guarded.
    // True when a capture token's root is a parameter or a
    // static claim: implicit fn provenance from that source
    // may cross the frame (ratified design decision, 2026-12-26), and the
    // caller guards the owner while the closure lives.
    bool tokenRootIsParameterOrStatic(
        const BorrowToken& token) const;
    // Conflict wording: when the live borrow guards a
    // closure (implicit fn provenance), the diagnostic is
    // the CAT0202 borrow-conflict family with the
    // owning-capture tutor, whatever the action was.
    std::string ownerConflictMessage(
        std::string_view ownerName, const BorrowToken& token,
        std::string_view action) const;
    std::string pathConflictMessage(
        std::string_view target,
        const BorrowToken& token) const;
    void adoptClosureValue(const Expr* source,
                           const std::string& carrierKey,
                           size_t frameDepth,
                           const std::string& carrierName = {});
    // True when a value of this type may hold a closure anywhere
    // inside it, following shape fields and choice payloads as
    // well as type parameters (`Holder`, `Maybe[fn(..)]`,
    // `Array[fn(..), 1]`, a user choice with an `fn` payload).
    bool typeContainsFnDeep(const ResolvedType& type) const;
    // Fn-deep, or a generic parameter anywhere in the
    // type arguments: `Bag[T]`/`Vec[T]`/`Maybe[T]` may
    // hold a claimer at instantiation even though no
    // concrete `fn` is spelled (integrasi42 audit).
    bool typeMayCarryClaim(const ResolvedType& type) const;
    bool typeContainsFnDeep(
        const SharedResolvedType& type) const;
    // Check/build parity for closure escape (audit 2026-12-23):
    // a borrow-capture closure adopted by a binding declared in
    // an outer scope than a captured owner may be called after
    // that owner drops, which the MIR gate rejects at build as
    // drop-while-borrowed. The same proof at `check`: every
    // capture token tagged `carrierKey` whose owner binding
    // sits deeper than `targetDepth` is an escape. A container
    // binding (`Maybe[fn(..)]`, `Array[fn(..), 1]`, a choice or
    // shape holding the closure) is a carrier exactly like a
    // plain `fn` binding, so the wrapper cannot launder it.
    // `targetEscapesFrame`: the receiving place is rooted at
    // a parameter, so the closure leaves this frame with the
    // caller: any capture token viewing an owner (a local
    // carrier's owner, or a parameter carrier itself) is an
    // escape, whatever the scope depths say. A static Pool
    // claim token is exempt: the static outlives every frame.
    void checkClosureCarrierScope(const AstNode* node,
                                  const std::string& carrierKey,
                                  size_t targetDepth,
                                  const std::string& targetName,
                                  bool targetEscapesFrame = false);
    // Carrier assign in a branch whose maker is kept
    // by an outer container later in the same branch
    // (`carrier = m()` then `olds.push(Bag { fs:
    // vec[m] })`, integrasi57 residual): at the
    // assign the captured owner still sits deeper
    // than the carrier, so the scope check above
    // reported an escape before the keeping store
    // could retarget the guard to the outer
    // container -- the no-branch form was exact.
    // While this flag is set (only around the plain
    // ident-assign scope check), a depth-only escape
    // is recorded instead of reported and resolved
    // when the owner's frame exits: exact when the
    // guard then roots at a binding no deeper than
    // the carrier (the outer keeping place), when
    // the carrier is killed before any later use, or
    // when it is never used after the block; a
    // carrier still used after the block with the
    // guard rooted in the exiting frame reports
    // exactly once, at the assign. A frame escape
    // (parameter place, return) is never deferred:
    // those sites report as before, and their report
    // suppresses the deferred one for the same owner.
    bool deferCarrierScopeEscape = false;
    struct DeferredCarrierScopeEscape {
        const AstNode* node = nullptr;
        std::string carrierKey;
        std::string targetName;
        size_t targetDepth = 0;
        std::string ownerName;
        std::string ownerIdentity;
        size_t ownerDepth = 0;
        size_t borrowId = 0;
        size_t loopDepth = 0;
        bool moveCarrierCapture = false;
    };
    std::vector<DeferredCarrierScopeEscape>
        deferredCarrierScopeEscapes;
    // Owner identities an escape report already named
    // in this body, and (carrier, owner name) pairs a
    // deferred report already named: one dangerous
    // carrier escape is one CAT0202, however many
    // branches or sites prove it.
    std::unordered_set<std::string>
        reportedEscapeOwnerIdentities;
    std::unordered_set<std::string>
        reportedDeferredEscapeKeys;
    // Carriers a deferred report already named: the
    // exitScope stored-element guard for the same
    // carrier (the inner container dropping before
    // the carrier's later call) is the same danger
    // proved a second way, not a second error.
    std::unordered_set<std::string>
        reportedDeferredCarrierKeys;
    // Carriers an exitScope stored-element guard
    // already reported in this module: the payload
    // drop inside a pick branch and the keeping
    // binding's scope exit are the same element
    // dropping, not two errors (integrasi61
    // residual).
    std::unordered_set<std::string>
        reportedScopeGuardCarrierKeys;
    // Claim the one diagnostic for a stored-element
    // guard danger on this binding (integrasi69
    // residual): a bound extraction splits one
    // guarded element between its container and the
    // keeping place, so reassigning the container
    // and dropping the keeping place before the
    // carrier's last use are the same danger, in
    // either order. Returns false when every guard
    // carrier on the binding was already reported
    // (the caller suppresses its restatement);
    // otherwise records one unreported carrier, so
    // a second guarded element on the same binding
    // still reports at its own site. A binding with
    // no stored-element guard always claims.
    bool claimStoredGuardReport(
        const TrackedVar& state);
    void resolveDeferredCarrierScopeEscapes(
        size_t frameDepth, const BlockStmt* block);
    // Returning a value that holds a borrow-capture closure
    // (directly, in a container, or through a call that hands
    // it back, generic identity included) escapes every
    // capture: the closure environment lives in this frame.
    // `frameDepth` is the pending-capture depth recorded
    // before the returned value was checked, so captures a
    // closure literal inside it created are seen even though
    // no binding adopted them; captures of a carrier the value
    // mentions are seen through its tagged tokens. A `move`
    // or non-capturing closure holds no capture token and
    // returns freely.
    void checkReturnClosureEscape(const AstNode* node, const Expr* value,
                                  size_t frameDepth);
    // A carrier value whose proven may-set names several
    // owners (a branch merge of views from different owners,
    // an unproven call whose borrow-typed inputs name
    // several owners, a copy of such a carrier) borrows every
    // candidate: acquire one token per candidate root, tagged
    // with the carrier key so last-use release and scope exit
    // drop them together; the first acquired token is the
    // carrier's lexical borrow. Mutating or moving any
    // candidate owner while the carrier is live then conflicts
    // at `check`, as the MIR gate rejects at build. When the
    // may-set is not proven (a closure call through a fn
    // parameter), the legacy collection of every borrow-typed
    // input and capture root is the conservative fallback.
    // `checkScope` reports a candidate owner that dies before
    // `targetDepth` (a binding/assignment/try target); a
    // transient guard (call argument, pick scrutinee) passes
    // false because the value is consumed in this scope.
    std::vector<BorrowToken> acquireCarrierCandidateTokens(
        Expr* source, const ResolvedType& carrierType,
        const std::string& carrierKey, const AstNode* node,
        size_t targetDepth, bool checkScope);
    // True when receiving `source` as a carrier must acquire
    // the whole candidate may-set instead of the single
    // resolved token: an unproven call (its resolved token
    // may name the wrong input) or a proven may-set wider
    // than one owner.
    bool carrierNeedsCandidateTokens(Expr* source) const;
    // Release exactly the token with this borrow id on its
    // root (transient/scrutinee guards), never an equal token
    // another carrier holds.
    void releaseBorrowTokenById(const BorrowToken& token);
    // True when a call handing back a borrowed view has no
    // body-proven single source in this module: an external
    // (cross-module or contract) callee, whose signature source
    // is only the export summary's conservative derivation, or
    // a closure. Such a result may borrow the receiver and/or
    // any borrow-typed argument, so carrier bindings must take
    // the multi-candidate path above instead of the single
    // resolved token.
    bool callResultSourceUnproven(Expr* source) const;
    // How control can leave a loop/scan, for definite assignment:
    // MaySkipBody merges the zero-iteration path into the exit
    // state; StopOnlyExit (unconditional `loop`, `loop true`)
    // exits only through `stop`; BodyEdgesExit (scan over an
    // Array, which always has at least one element) exits
    // through the body's fallthrough/`skip`/`stop` edges, never
    // zero iterations; NeverEnter (`loop false`) keeps the
    // entry state.
    enum class LoopEntry { MaySkipBody, StopOnlyExit, BodyEdgesExit, NeverEnter };
    // Runs one loop/scan iteration, then re-validates it from the merged
    // back-edge state so a move in one iteration is caught when the next
    // iteration would reuse the value.
    void checkRepeatedBody(const std::function<void()>& runIteration,
                           LoopEntry entry = LoopEntry::MaySkipBody,
                           bool mayRepeat = true);
    void checkExpr(Expr* expr, bool isConsume);
    // Per-node-kind helpers split out of checkExpr (frame
    // size on deep chains; see ownership_expressions.cpp).
    void checkIfExpr(IfExpr* ifExpr, Expr* expr, bool isConsume);
    void checkPickExpr(PickExpr* pickExpr, Expr* expr, bool isConsume);
    void checkClosureExpr(ClosureExpr* closure, Expr* expr,
                          bool isConsume);
    void checkBinaryExpr(BinaryExpr* binary, Expr* expr,
                         bool isConsume);
    void checkCallExpr(CallExpr* call);
    // A helper that may drop an element of a
    // `ref mut` parameter place must not receive a
    // place holding a stored-element guard (see
    // ownership_helper_drop.cpp).
    void checkHelperDropMutation(CallExpr* call);
    void consumePatternSource(const Expr* expr);
    // Stored-element guards rooted at a pick/destructure
    // scrutinee (`pick holder { Some(m2) ... }` where
    // `holder` adopted a guarded sibling): consuming
    // the scrutinee transfers the element to the
    // payload binding, so the guard is saved here at
    // the consume and adopted (root retargeted) by
    // every payload binding the pattern registers;
    // consuming a payload before the carrier's last
    // use then conflicts exactly as consuming the
    // scrutinee would. Cleared when the pick/bind
    // statement finishes registering its branches.
    std::vector<BorrowToken> pendingPickStoredGuards;
    void adoptPendingPickStoredGuards(
        const std::string& targetName);
    // True when this pick branch actually moves/drops an
    // owned payload out of the scrutinee: a variant whose
    // payload contains owned storage, or a catch-all
    // wildcard whose remaining variants (those no earlier
    // branch covers) may carry owned storage. A
    // payload-less or plain-payload variant -- and a
    // wildcard left with only such variants, like `_`
    // after `Some(s)` on `Maybe[String]` -- leaves the
    // scrutinee value in place, so that branch starts from
    // the pre-pick state and a write-back in every
    // consuming branch makes the holder readable again
    // after the pick (integration batch 30 pick reinitialization,
    // wildcard form integration batch 32).
    bool pickBranchConsumesScrutinee(
        const std::vector<PickBranch>& branches, size_t branchIndex,
        const ResolvedType& pickedType);
    void registerTuplePatternBindings(const PickPattern* pattern, const ResolvedType& type);
    // Registers every binding in a pick pattern tree with its payload
    // type, recursing through nested variant and tuple patterns.
    // carrierBorrow, when set, is the borrow the picked value carries
    // (try_get's Result[ref T, ArenaError]); a branch binding of
    // borrow-carrier type inherits it as its lexical borrow. When
    // `borrowed` (the scrutinee is a `ref`/`ref mut` choice, or a
    // nested column under one), an owned-containing payload binds
    // as `ref payload` and a wildcard drops nothing: the owner
    // still holds the payload.
    void registerPickPatternBindings(
        const PickPattern* pattern, const ResolvedType& type, int depth = 0,
        bool dropFlatWildcards = true,
        const BorrowToken* carrierBorrow = nullptr,
        const std::string& scrutineeCarrierKey = {},
        bool borrowed = false,
        const FnClaimSummary* scrutineeSummary = nullptr,
        const std::string& summaryPath = {},
        bool scrutineeProvenWritableSpan = false);
    // True when any branch pattern binds a payload that borrows
    // the scrutinee's storage (an owned-containing payload bound
    // under a borrowed scrutinee, or a borrow-carrying payload):
    // the pick then needs a guard borrow on the owner for the
    // whole branch, so mutating the owner -- including through
    // the `ref mut` scrutinee itself -- conflicts while the
    // binding is live. Wildcard/plain-copy-only patterns need
    // no guard.
    bool pickBindsBorrowedPayload(
        const std::vector<PickBranch>& branches,
        const ResolvedType& pickedType);
    // Acquires the guard borrows for a borrowed-scrutinee pick
    // whose scrutinee is a named carrier (parameter, local view):
    // one read-only token per candidate owner the carrier may
    // borrow, nested under the carrier's own borrow, released by
    // the caller after the pick. Returns the acquired tokens;
    // `carrierBorrow` is updated to the guard when the named
    // carrier had no lexical token of its own (a parameter).
    std::vector<BorrowToken> acquirePickGuardBorrows(
        Expr* scrutinee, const std::string& scrutineeCarrierKey,
        std::optional<BorrowToken>& carrierBorrow);
    // True when a value of this type owns data anywhere inside it
    // (including a nested choice payload such as Maybe[String]).
    // Delegates to the one sema predicate.
    bool pickTypeContainsOwned(const ResolvedType& type, std::unordered_set<std::string>& visiting, int depth = 0);

    void enterScope(const BlockStmt* block = nullptr, ScopeKind kind = ScopeKind::Normal);
    void exitScope();
    void defineTrackedVar(const std::string& name, const TrackedVar& state);
    std::optional<std::pair<size_t, size_t>> findBindingPosition(std::string_view identity) const;
    bool borrowFitsBindingScope(const BorrowToken& token, const std::pair<size_t, size_t>& target) const;
    void recordDropBeforeStmt(
        const Stmt* stmt,
        const std::string& name,
        const ResolvedType& type,
        const std::string& bindingKey = {},
        bool conditional = false);
    void recordDropFlagClear(const Expr* expr, const std::string& name, const TrackedVar& state);
    std::vector<DropAction> collectUnwindDrops(std::optional<ScopeKind> stopAfterKind) const;
    // spanReceiver marks the transient receiver borrow of a builtin
    // `span()` call, the one receiver borrow that may reborrow from a
    // `ref mut` carrier instead of conflicting with it.
    void acquireView(Expr* expr, const ResolvedType& viewType, bool spanReceiver = false);
    void releaseView(Expr* expr, const ResolvedType& viewType, bool spanReceiver = false);
    // Method receiver reborrow: a receiver that is itself a borrow
    // carrier (`ref mut` binding, nested arena payload borrow) lends
    // its borrow to the call instead of conflicting with itself.
    void acquireReceiverView(Expr* expr, const ResolvedType& viewType);
    void releaseReceiverView(Expr* expr, const ResolvedType& viewType);
    bool branchLocalViewEscapes(Expr* expr, const ResolvedType& viewType, size_t branchScopeDepth) const;
    const FunctionSignature* resolveCallSignature(const Expr* callee) const;
    std::optional<MethodSignature> resolveMethodSignature(const Expr* callee) const;
    // The operator implementation a binary expression lowers
    // to (`a + b` is `Holder.add(ref a, ref b)`), or nullptr
    // for a plain arithmetic/comparison operator. A
    // borrow-carrying operator result has the same provenance
    // contract as the explicit method call.
    const FunctionSignature* resolveOperatorSignature(
        const BinaryExpr* binary) const;
    bool operatorResultSourceUnproven(Expr* source) const;
    std::optional<BorrowToken> resolveBorrowPath(Expr* expr) const;
    // True when the expression provably borrows no owner: a
    // string literal or static binding, a payload-less carrier
    // (`None`, `Fail(...)`), a carrier wrapping a static payload
    // (`Some("static")`), or an `if`/`pick` whose every branch
    // tail is one of those. Such a branch merges with a
    // view-carrying branch: the merged carrier may borrow the
    // view's owner, and only that owner.
    bool isStaticBorrowExpr(Expr* expr) const;
    // The variant name when `expr` constructs a tracked borrow
    // carrier (`Maybe[Span]`/`Maybe[Str]`/`Result[ref T,
    // ArenaError]`), else nullopt.
    std::optional<std::string> borrowCarrierVariant(const Expr* expr) const;
    // The proven may-set of owners `expr`'s carrier value may
    // borrow, or nullopt when it is not proven completely.
    // A payload-less/static carrier proves the empty set; a
    // binding/place, a carrier wrapping a proven payload, a
    // builtin or body-proven call proves its one owner; an
    // unproven call (contract/generic-bound method, export
    // summary the body walk could not prove, a local fn whose
    // returns merge parameter sources) proves the set of its
    // borrow-typed inputs -- the receiver only when it is
    // borrow-typed, each borrow/Fn-typed argument -- because
    // a safe body may only return a borrow of a borrow-typed
    // parameter/receiver or a static (the same candidate
    // argument the MIR gate stamps). Foreign and closure
    // results, and an unproven call with no borrow-typed
    // input at all, stay unknown and conservative.
    std::optional<std::vector<BorrowToken>> borrowCandidateSet(
        Expr* expr) const;
    // Place token for a storage-owner place (a Vec/Array/Map/
    // Set/Queue/Arena/Pool or shape value) whose fn payload
    // proved the empty capture set: a view derived from that
    // place borrows the place itself, so the empty closure
    // provenance must not leave the view guarding no owner.
    std::optional<BorrowToken> ownerPlaceToken(Expr* expr) const;
    // Provenance record for `expr`: the candidate may-set
    // above plus a representative token (the sole candidate,
    // or the legacy resolved token when the may-set is
    // wider/unknown; a receiving binding acquires every
    // candidate, not only this token).
    BorrowProvenance borrowProvenanceOf(Expr* expr) const;
    // Legacy exactness for merges that were already legal: a
    // binding/place, a carrier wrapping an exact payload, a
    // builtin or body-proven call, or a branch merge of
    // exact tails. An unproven call is not exact here even
    // when its candidate set names one owner; that merge is
    // admitted by the single-candidate union in the merge
    // checks; a wider proven may-set merges through the
    // candidate union and binds every candidate, while an
    // unknown may-set must not collapse to the one resolved
    // token and skip the multi-candidate guard.
    bool borrowProvenanceIsExact(Expr* expr) const;
    std::optional<std::string> resolveBorrowRootName(Expr* expr) const;
    // preserveSpanBorrowKind is set only for a binding initializer,
    // which moves the source Span binding: copying a Span that is
    // proven to be the unique mutable view keeps that proof on the
    // copy. Assignment does not move the source, so it must not
    // preserve the proof and alias two mutable views.
    std::optional<BorrowToken> resolveBorrowToken(
        Expr* expr, const ResolvedType& viewType, bool spanReceiver = false,
        bool preserveSpanBorrowKind = false) const;
    // Reports the repeatable-closure capture move error when `state`
    // is an owned closure capture; returns true when it fired.
    bool rejectCaptureMove(const AstNode* node, const std::string& name, const TrackedVar& state);
    // For a Span reborrow source: the source carrier's view kind and the
    // ancestor borrow ids a derived Span/`ref mut Span` is nested under.
    // `hasLexicalChain` is false for parameter carriers, which keep the
    // legacy untracked behavior.
    struct ReborrowSource {
        std::string viewKind;
        std::vector<size_t> ancestorIds;
        bool hasLexicalChain = false;
    };
    std::optional<ReborrowSource> resolveSpanReborrowSource(Expr* expr) const;
    bool acquireBorrowToken(const BorrowToken& token, const AstNode* node);
    void releaseBorrowToken(const BorrowToken& token);
    void releaseLexicalBorrow(TrackedVar& state);
    // A write through a borrow carrier (`cell = 5`, `cell += 1`)
    // keeps the carrier's lexical borrow live and conflicts with
    // every other active borrow of its root except the carrier's
    // own token and the ancestors it is nested under: while a
    // reborrow of the carrier is live, the parent is suspended.
    void checkWriteThroughCarrier(const AstNode* node, const TrackedVar& state);
    ResolvedType typeOfExpr(const Expr* expr) const;
    // Flow-current Fn category for a tracked slot: rebinding a
    // closure slot to a different literal replaces the category
    // tree (borrow View vs move Owned vs non-capturing Plain),
    // mirroring the sema category state, so a later consume
    // decision judges the literal the slot actually holds.
    void copyFnCategories(ResolvedType& target,
                          const ResolvedType& source) const;
    bool isTrackedOwned(const ResolvedType& type) const;
    bool shouldScheduleDrop(const TrackedVar& state) const;
    bool shouldScheduleConditionalDrop(const TrackedVar& state) const;
    void mergeTrackedState(TrackedVar& target, const TrackedVar& source) const;
    std::unordered_map<std::string, TrackedVar> retainExistingStates(
        const std::unordered_map<std::string, TrackedVar>& baseline,
        const std::unordered_map<std::string, TrackedVar>& current) const;
};

} // namespace claw::frontend
