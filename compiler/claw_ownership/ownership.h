#pragma once

#include "claw_semantic/type_checking/types.h"

#include <functional>
#include <optional>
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
struct BlockStmt;
struct PickPattern;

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

    // Diagnostic metadata travels with the active token through branch snapshots.
    // It is deliberately excluded from semantic borrow identity.
    SourceSpan originSpan;

    bool operator==(const BorrowToken& other) const {
        return rootName == other.rootName && accessPath == other.accessPath &&
            viewKind == other.viewKind && rootBindingIdentity == other.rootBindingIdentity;
    }
};

// Definite-assignment lattice (Setya, 2026-12-22): an uninitialized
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
    // hidden drop flag says a value is present (Setya,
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
    // Declared without an initializer (`val x: T` / `var x: T`).
    // For an immutable binding this is the deferred `val`: one
    // assignment on every path initializes it, any other
    // assignment is an error (Setya, 2026-12-22).
    bool declaredUninitialized = false;
    // Loop/scan nesting depth where this binding was defined.
    // Last-use borrow release never fires for a carrier defined
    // outside a repeating body while checking inside it: the
    // next iteration would use the carrier again after the
    // release point (dataflow borrow, PRD section 22 point 5).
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
};

// One use or carrier-rebind kill in a function body, recorded
// by the last-use walker in ownership_liveness.cpp. Context is
// the stack of enclosing conditional/repeating bodies.
struct CarrierLivenessEvent {
    size_t sequence = 0;
    bool isKill = false;
    std::string bindingKey;
    std::vector<const void*> context;
};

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
    size_t nextBindingIdentity = 0;
    size_t nextBorrowId = 1;
    std::vector<LoopEdgeCollector> loopEdgeStack;
    // Last-use (dataflow) borrow release, per function: the
    // textually last identifier use of each name, and the names
    // a closure body mentions (a captured carrier can be used
    // whenever the closure is called, so it is never released
    // early). Name-based on purpose: a shadowed same-name
    // binding only ever keeps a borrow alive longer.
    std::unordered_map<std::string, SourceSpan> lastUseByName;
    std::unordered_set<std::string> closureMentionedNames;
    // Kill-aware extension of the same analysis: every use of a
    // name and every plain rebind (`view = data.span()`) of a
    // borrow carrier, in walker sequence order. A rebind kills
    // the carrier's previous borrow, so uses after it belong to
    // the new borrow and must not keep the old one alive across
    // an owner mutation before the rebind. The kill only counts
    // when it targets the exact binding (backendBindingKey, so
    // a shadowed same-name rebind never kills the outer
    // carrier) and sits in the exact conditional/repeating
    // context of the conflicting statement (context is the
    // stack of enclosing branch/loop/scan/pick/try/closure
    // bodies; plain blocks and `scope` are transparent). A
    // conditional rebind therefore never releases: the path
    // that skips it would still read the old view after the
    // join. Uses recorded for a name are name-based, so a
    // shadowed use between the statement and the kill only ever
    // blocks the release.
    std::unordered_map<std::string, std::vector<CarrierLivenessEvent>> carrierEventsByName;
    std::unordered_map<const Stmt*, size_t> stmtSequence;
    std::unordered_map<const Stmt*, std::vector<const void*>> stmtContext;
    size_t loopDepth = 0;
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
    // at or after `stmt`, or whose next event after `stmt` is a
    // same-context rebind killing the current borrow with no
    // use in between (borrow spec is dataflow; the lexical
    // scope end is only the fallback). Conservative guards:
    // closure-mentioned names, carriers defined outside the
    // current repeating body, and tokens shared with another
    // live binding (pick/try carrier inheritance) never release
    // early. Branch joins union active borrows, so a release on
    // one path cannot hide a borrow still live on another.
    void releaseDeadLexicalBorrows(const Stmt* stmt);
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
    void checkCallExpr(CallExpr* call);
    void consumePatternSource(const Expr* expr);
    void registerTuplePatternBindings(const PickPattern* pattern, const ResolvedType& type);
    // Registers every binding in a pick pattern tree with its payload
    // type, recursing through nested variant and tuple patterns.
    // carrierBorrow, when set, is the borrow the picked value carries
    // (try_get's Result[ref T, ArenaError]); a branch binding of
    // borrow-carrier type inherits it as its lexical borrow.
    void registerPickPatternBindings(
        const PickPattern* pattern, const ResolvedType& type, int depth = 0,
        bool dropFlatWildcards = true,
        const BorrowToken* carrierBorrow = nullptr);
    // True when a value of this type owns data anywhere inside it
    // (including a nested choice payload such as Maybe[String]).
    bool pickTypeContainsOwned(const ResolvedType& type, std::unordered_set<std::string>& visiting);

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
    std::optional<BorrowToken> resolveBorrowPath(Expr* expr) const;
    bool isStaticBorrowExpr(Expr* expr) const;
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
    bool isTrackedOwned(const ResolvedType& type) const;
    bool shouldScheduleDrop(const TrackedVar& state) const;
    bool shouldScheduleConditionalDrop(const TrackedVar& state) const;
    void mergeTrackedState(TrackedVar& target, const TrackedVar& source) const;
    std::unordered_map<std::string, TrackedVar> retainExistingStates(
        const std::unordered_map<std::string, TrackedVar>& baseline,
        const std::unordered_map<std::string, TrackedVar>& current) const;
};

} // namespace claw::frontend
