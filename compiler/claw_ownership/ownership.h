#pragma once

#include "claw_semantic/type_checking/types.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace claw::frontend {

class SemanticAnalyzer;
struct AstNode;
struct ModuleDecl;
struct Decl;
struct FnDecl;
struct Stmt;
struct Expr;
struct CallExpr;
struct BinaryExpr;
struct IfExpr;
struct PickExpr;
struct ClosureExpr;
struct BlockStmt;
struct PickPattern;
struct PickBranch;

struct BorrowToken {
    std::string rootName;
    std::vector<std::string> accessPath;
    std::string viewKind;
    std::string rootBindingIdentity;

    // Unique identity of a lexical borrow (0 for transient call borrows).
    // A reborrow derived from a lexical carrier (Span from `ref mut`, or
    // `ref mut Span` from such a Span) records the exact ancestor borrow
    // ids it is nested under; only those ancestors are exempt from the
    // conflict check, never another borrow that merely shares the path.
    // Excluded from operator== like originSpan: branch joins must still
    // recognize the same borrow acquired in each branch as one token.
    size_t borrowId = 0;
    std::vector<size_t> reborrowAncestorIds;

    // Backend binding key of the carrier binding that acquired
    // this borrow, when a named carrier did. Branch/loop joins
    // can carry an active token past the point where the
    // carrier's own lexical token was merged away or replaced
    // by another path's token; this key lets last-use release
    // still find exactly that carrier's tokens (never an
    // alias carrier's equal token). Excluded from operator==
    // for the same join reason as borrowId.
    std::string carrierBindingKey;

    // Closure-capture source: when this token guards a closure
    // capture, the binding the capture was taken from. The
    // token root is the ultimate owner (a Map/Pool/Arena whose
    // stored value a pick pattern bound), but the capture
    // itself dies with the pattern/carrier binding, which can
    // be nested deeper than the owner: storing the closure
    // into a container declared at the owner's depth still
    // escapes the capture (the owner may be mutated or the
    // entry removed once the pick branch ends). The escape
    // scope check therefore measures this binding's depth
    // when it is deeper. Excluded from operator== like
    // carrierBindingKey.
    std::string captureSourceName;
    std::string captureSourceBindingIdentity;

    // Diagnostic wording only: this guard came from a
    // `move` capture of a carrier/view (`move || s[0]`), so
    // an escape diagnostic must not call the closure a
    // borrow-capture closure or tutor writing `move` -- it
    // already is; the view bits were copied, the owner was
    // not. Excluded from operator== like the fields above.
    bool moveCarrierCapture = false;
    // A reserved destination-place borrow: held only while
    // an assignment's right-hand side evaluates, because
    // the store address (`bags[0].value = ...`) is
    // materialized before the value exists. It conflicts
    // with a `ref mut` borrow or mutation of the same place
    // in any branch of the value (a `push` that reallocates
    // under the address, a `reset` that drops the payload
    // the store then drops again), but not with a shared
    // transient read that ends before the store, and not
    // with another reservation. Excluded from operator==
    // like borrowId.
    bool reservedPlace = false;

    // Diagnostic metadata travels with the active token through branch snapshots.
    // It is deliberately excluded from semantic borrow identity.
    SourceSpan originSpan;

    bool operator==(const BorrowToken& other) const {
        return rootName == other.rootName && accessPath == other.accessPath &&
            viewKind == other.viewKind && rootBindingIdentity == other.rootBindingIdentity;
    }
};

// Definite-assignment lattice (ratified design decision, 2026-12-22): an uninitialized
// `var` may be declared, but every read needs the value assigned on
// every path reaching it. Branch/loop joins keep *why* a value may
// be unavailable distinct, so the diagnostic can tutor the actual
// cause instead of calling a maybe-uninitialized value "moved".
enum class StorageState {
    Initialized,
    Uninitialized,
    Moved,
    // Assigned on some paths, still uninitialized on others.
    MaybeUninitialized,
    // Live on some paths, moved away on others.
    MaybeMoved,
    // Unavailable on every path, but for different reasons
    // (uninitialized here, moved there).
    MaybeUnavailable,
};

struct DropAction {
    std::string name;
    ResolvedType type;
    std::string bindingKey;
    // The binding may or may not hold a value here (assigned on
    // some paths, moved on others): the drop runs only when the
    // hidden drop flag says a value is present (ratified design decision,
    // 2026-12-22). Definite drops stay unconditional and pay
    // nothing.
    bool conditional = false;
};

// One hidden drop-flag clear, recorded at the exact expression
// that moves an owned binding out. MIR lowering emits the flag
// store there; bindings that never reach a conditional drop
// have their flag stores removed again, so definite code pays
// nothing.
struct DropFlagClear {
    std::string name;
    std::string bindingKey;
};

struct OwnershipResult {
    std::unordered_map<const Stmt*, std::vector<DropAction>> dropsBeforeStmt;
    std::unordered_map<const BlockStmt*, std::vector<DropAction>> dropsAtBlockEnd;
    std::unordered_map<const Expr*, std::vector<DropFlagClear>> dropFlagClears;
};

struct TrackedVar {
    ResolvedType type;
    bool isMutableStorage = false;
    StorageState storageState = StorageState::Initialized;
    std::vector<BorrowToken> activeBorrows;
    std::optional<BorrowToken> lexicalBorrow;
    std::string backendBindingKey;
    std::string bindingIdentity;
    bool isStaticBorrow = false;
    // Inside a closure body, a capture binding is the closure's own
    // storage, reused on every call. Moving an owned capture (into a
    // local, a call, or the tail/return value) would leave it empty
    // for the next call, so capture moves are rejected; parameters
    // and fresh locals are per-call and may move freely.
    bool isClosureCapture = false;
    // A function parameter (receiver included): storage the
    // caller owns, so storing a closure that views another
    // owner into a parameter-rooted place escapes this frame
    // even when the viewed owner is a local of this frame.
    bool isParameter = false;
    // Declared without an initializer (`val x: T` / `var x: T`).
    // For an immutable binding this is the deferred `val`: one
    // assignment on every path initializes it, any other
    // assignment is an error (ratified design decision, 2026-12-22).
    bool declaredUninitialized = false;
    // Loop/scan nesting depth where this binding was defined.
    // A carrier defined outside a repeating body only releases
    // inside it through the structured flow proof (no path,
    // including the next iteration, reads it before a rebind
    // kill), never through the textual last-use shortcut: the
    // next iteration would use the carrier again after a
    // release point the shortcut cannot see (dataflow borrow,
    // PRD section 22 point 5).
    size_t definedLoopDepth = 0;
};

struct ScopeBinding {
    std::string name;
    std::string bindingIdentity;
    std::optional<TrackedVar> previousState;
};

enum class ScopeKind {
    Normal,
    LoopBoundary,
    FunctionBoundary,
};

struct ScopeFrame {
    const BlockStmt* block = nullptr;
    ScopeKind kind = ScopeKind::Normal;
    std::vector<ScopeBinding> bindings;
};

// States captured at `skip` (back edge) and `stop` (loop exit) so loop
// checking can merge every edge, not only fallthrough.
struct LoopEdgeCollector {
    std::vector<std::unordered_map<std::string, TrackedVar>> skipStates;
    std::vector<std::unordered_map<std::string, TrackedVar>> stopStates;
};

struct BorrowProvenance {
    std::optional<BorrowToken> token;
    bool isStaticBorrow = false;
    // The proven may-set of owners this carrier value may
    // borrow, when it is known completely: empty for a
    // payload-less/static carrier, one token for an exact
    // view or an unproven call whose borrow-typed inputs all
    // name the same owner, several for a multi-candidate
    // carrier. `candidatesKnown` false means the may-set is
    // not proven (a foreign/closure result, a call with no
    // borrow-typed input, an unknown input provenance), so
    // merges stay conservative. `token` is a representative
    // token: the sole candidate when there is one, otherwise
    // the legacy resolved token; a receiving binding acquires
    // one token per candidate in the proven may-set.
    std::vector<BorrowToken> candidates;
    bool candidatesKnown = false;
};

// One use or carrier-rebind/define kill in a function body,
// recorded by the last-use walker in ownership_liveness.cpp.
// Context is the stack of enclosing structured bodies.
enum class CarrierEventKind { Use, Kill };

struct CarrierLivenessEvent {
    size_t sequence = 0;
    CarrierEventKind kind = CarrierEventKind::Use;
    std::string bindingKey;
    std::vector<const void*> context;
};

// One return/stop/skip exit in a function body, with the same
// structured context. The flow proof tracks an exit until it
// crosses the repeat it targets.
enum class CarrierExitKind { Return, Stop, Skip };

struct CarrierExitEvent {
    size_t sequence = 0;
    CarrierExitKind kind = CarrierExitKind::Return;
    std::vector<const void*> context;
};

// One structured body the walker entered: a branch of an
// `if`/`pick` group, a loop/scan body, a `try` fail block, a
// short-circuit right operand, or a closure body. The
// sequence interval is the contiguous textual region of the
// body. For a repeat, maySkip means zero iterations are
// possible (conditional loop, scan that may be empty) and
// fallthroughExits means falling off the body can leave the
// repeat (conditional loop, scan); an unconditional loop
// leaves only through stop/return and `loop false` never
// enters. For an optional right operand, maySkip means it
// may never evaluate and neverEnters means a literal left
// operand proves it never does.
enum class CarrierContextKind { AltBranch, Repeat, TryFail, Optional, Closure };

struct CarrierContextInfo {
    CarrierContextKind kind = CarrierContextKind::AltBranch;
    const void* group = nullptr;
    size_t startSequence = 0;
    size_t endSequence = 0;
    bool maySkip = false;
    bool fallthroughExits = false;
    bool neverEnters = false;
};

// One `if`/`pick` branch group. Branches are context ids in
// source order; a null branch is a missing `else`, which
// keeps the borrow live at the join. A literal `if`
// condition selects the one branch that can run.
struct CarrierAltGroup {
    std::vector<const void*> branches;
    std::optional<bool> literal;
    size_t startSequence = 0;
    size_t endSequence = 0;
};

// FnClaimSummary lives in types.h: the summary travels
// in an exported signature across the module boundary.
struct ClaimEnv;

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
    std::vector<CarrierExitEvent> carrierExits;
    std::unordered_map<const void*, CarrierContextInfo> carrierContexts;
    std::unordered_map<const void*, CarrierAltGroup> carrierAltGroups;
    std::unordered_map<const Stmt*, size_t> stmtSequence;
    std::unordered_map<const Stmt*, std::vector<const void*>> stmtContext;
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
    std::unordered_map<std::string, FnClaimSummary>
        pendingParamClaimSeed;
    std::unordered_set<std::string> claimRecheckVisited;
    // Declarations whose body may claim a static root
    // (directly, through a parameter closure, or through
    // a bound dispatch): a generic instantiation or a
    // call while the caller holds a claim live rechecks
    // exactly those bodies, never every generic call.
    std::unordered_set<std::string> fnMayClaim;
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
                       bool closureReturns = false) const;
    // Summary of the claim obtaining `expr`'s value
    // makes, spelled at depth 1: the summary a closure
    // returning this value carries. Concrete roots, a
    // parameter dependency when the claim flows through
    // an input closure, and dispatch terms all travel;
    // unknown provenance poisons.
    FnClaimSummary claimEventSummaryIn(
        const Expr* expr, const ClaimEnv& env,
        size_t depth) const;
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
    void maybeRecheckClaimInstantiation(
        CallExpr* call, const FunctionSignature* signature,
        const std::optional<MethodSignature>& methodSignature);
    // An imported callee's claim effects (its body is in
    // another module, so no recheck is possible): two
    // simultaneously live claims of one root inside it,
    // or one claim while the caller holds that root
    // live, reject CAT0202 at the call.
    void checkClaimEffects(
        CallExpr* call, const FunctionSignature* signature,
        const std::optional<MethodSignature>& methodSignature);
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
    void reportError(const AstNode* node, const std::string& msg);
    void reportError(const SourceSpan& span, const std::string& msg, const std::string& primaryLabel, const std::vector<DiagnosticLabel>& secondaryLabels);
    std::optional<SourceSpan> borrowOrigin(const BorrowToken& token) const;
    void checkDecl(Decl* decl);
    void checkFnDecl(FnDecl* fn);
    void checkStmt(Stmt* stmt);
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
    void duplicateClosureCaptureTokens(const Expr* source,
                                       const std::string& carrierKey);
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
                           LoopEntry entry = LoopEntry::MaySkipBody);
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
    void consumePatternSource(const Expr* expr);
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
        bool borrowed = false);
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
