#pragma once

#include "claw_semantic/name_resolution/scope.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace claw::frontend {

struct AstNode;
struct Decl;
struct ImplementsDecl;
struct ModuleDecl;
struct FnDecl;
struct ShapeDecl;
struct ChoiceDecl;
struct Stmt;
struct BlockStmt;
struct Expr;
struct ExprStmt;
struct TypeNode;
struct ScopeStmt;
struct ShapeInitExpr;
struct PickPattern;
struct CallExpr;
struct IdentExpr;
struct MemberExpr;
struct IndexExpr;
struct TypeBound;
struct IfExpr;
struct PickExpr;
struct PickBranch;
struct ClosureExpr;
struct BinaryExpr;
struct FStringExpr;
struct TupleExpr;
struct ArrayExpr;
struct BorrowExpr;
struct UnaryExpr;

struct NamedBorrowScope {
    std::string name;
    SourceSpan span;
    int lexicalDepth = 0;
    bool isFormalParameter = false;
};

// One nominal instantiation on a layout/drop expansion stack.
// The nominal identity alone cannot decide a cycle: a finite
// nested instantiation (`Wrap[Wrap[Int32]]` holding a
// `Wrap[Int32]` field) revisits the nominal with strictly
// smaller type arguments and terminates, while a recursive
// definition (`Node[T] { next: Node[Vec[T]] }`) revisits it
// with arguments that do not shrink and expands forever.
// `paramSize` is the total node count of the type arguments,
// the well-founded measure that separates the two.
struct NominalExpansion {
    std::string nominal;
    std::string display;
    std::size_t paramSize = 0;
};

// A branch tail or generic-call argument whose bare choice
// cases sit in expected-type positions (the tail itself, a
// nested if/pick tail, a collection element, a generic
// call argument, a payload argument): analysis is deferred
// until the sibling branches (or the generic binding from the
// other arguments / expected result) determine the one type
// the cases are checked against, exactly as an annotation
// would supply it. `scope` and the depths are captured where
// the expression sits, so resolution re-enters that context.
// Flow-current closure-capture categories of the visible
// Fn-carrying variable symbols: one category tree (preorder
// over ResolvedType::params) per symbol. The `fn(A) -> R` type
// does not distinguish borrow from move captures, so a slot's
// category is the may-borrow provenance of the literal it
// currently holds -- View for a borrow capture, Owned for a
// `move` capture, Plain for a non-capturing closure or a
// parameter -- updated on assignment and joined at branch
// merges, never a snapshot of the declaration. Two literals
// sharing one slot in sequence keep separate fates: rebinding
// a borrow slot to a `move` literal makes a later store legal,
// and rebinding a `move` slot to a borrow literal makes the
// same store CAT0114.
using FnCategoryState =
    std::vector<std::pair<std::shared_ptr<Symbol>, std::vector<TypeCategory>>>;

struct DeferredBareCaseExpr {
    Expr* expr = nullptr;
    std::vector<std::string> caseNames;
    size_t index = 0;
    Scope* scope = nullptr;
    int lexicalDepth = 0;
    int conditionalDepth = 0;
    int rawDepth = 0;
    bool encountered = false;
    // Category state where the deferred expression sits, so
    // resolving it after its sibling branches reads the slot
    // categories of its own branch, not the merged ones.
    FnCategoryState fnCategories;
};

namespace sema_detail {
struct CallResolutionState;
} // namespace sema_detail

class SemanticAnalyzer {
public:
    // The edition this unit's package targets (claw.toml
    // `edition`, defaulting to the current edition when absent
    // or for a standalone file). `@since`/`@deprecated` use
    // sites gate against the language version it selects.
    explicit SemanticAnalyzer(std::vector<ImportedBinding> importedBindings = {}, TargetSpec target = defaultTargetSpec(),
                              std::string edition = compat::currentEdition());

    void analyze(ModuleDecl* module);
    const std::vector<Diagnostic>& warnings() const;

    const AnalysisResult& result() const;
    const FunctionSignature* lookupFunctionSignature(const FnDecl* fn) const;
    const FunctionSignature* lookupFunctionSignature(const std::string& name) const;
    const FunctionSignature* lookupCallableSignature(const Expr* callee) const;
    std::optional<MethodSignature> lookupMethodSignature(const Expr* callee,
        std::optional<size_t> argCount = std::nullopt) const;
    const ResolvedType* lookupExprType(const Expr* expr) const;
    // True when a value of this type may carry implicit fn
    // provenance (borrow carrier, may-carry generic, or an
    // `fn` anywhere inside, expanding nominal fields).
    // MIR lowering stamps store effects only for such
    // values, so storing a plain copy binds no owner.
    bool typeMayCarryFnProvenance(
        const ResolvedType& type) const;
    bool typeContainsFnNominal(const ResolvedType& type) const;
    // Operator method signature recorded for a binary/unary
    // expression, specialized at its instantiation when the
    // resolved implementation's equation proves a subset.
    // Nullptr for a plain scalar operator with no method.
    const FunctionSignature* lookupOperatorSignature(
        const Expr* expr) const;
    bool isPlaceExpression(const Expr* expr) const;
    const ShapeInfo* lookupShape(const std::string& name) const;
    const ChoiceInfo* lookupChoice(const std::string& name) const;
    // Identity-aware lookup for a resolved type: an identity-carrying
    // type resolves only to its own declaration (nullptr when that
    // declaration was not imported, so its fields/variants stay
    // private); a bare type keeps the name lookup.
    const ShapeInfo* lookupShapeForType(const ResolvedType& type) const;
    const ChoiceInfo* lookupChoiceForType(const ResolvedType& type) const;
    // True when a value of this type owns data anywhere inside it
    // (including a nested choice payload such as Maybe[String]).
    // Choice and tuple types carry the Owned category as
    // containers; what matters is whether a payload inside them
    // owns data, so a payload-less choice and a plain-payload
    // choice own nothing, while a shape (an owned aggregate)
    // always counts. One predicate for sema, ownership, and MIR:
    // it decides both whether picking the type consumes the
    // scrutinee and whether a payload bound under a borrowed
    // scrutinee binds as `ref payload` instead of moving out.
    bool pickTypeContainsOwned(const ResolvedType& type) const;
    // The type a payload binding gets when the pick scrutinee is
    // borrowed (`ref`/`ref mut` choice, or a nested borrowed
    // column): an owned-containing payload binds as a read-only
    // `ref payload` view of the owner's slot -- never a move and
    // never a silent copy -- while a plain payload keeps copying
    // exactly as it did before, and a payload that is already a
    // borrow (Str, Span, Maybe[ref T]) keeps its own type.
    ResolvedType borrowedPickBindingType(const ResolvedType& payloadType) const;
    // True when a value of `type` is plain data all the way
    // down: scalars, Bool, Char, Unit, and aggregates
    // (shape/choice/Array/Tuple/Maybe/Result/Range) whose
    // every part is plain. No owned storage, no borrowed
    // storage, no closure environment, no generic parameter
    // (whose instantiation could be owned). Reading such a
    // value through a `ref`/`ref mut` copies it out; the
    // copy borrows nothing. Used by sema copy-out checks and
    // MIR lowering stamps.
    bool isPlainCopyType(const ResolvedType& type) const;
    // True when `from` is a `ref`/`ref mut` view of the plain
    // type `to`, so the value copies out into a `to` slot
    // instead of the borrow being stored there. An owned or
    // owned-aggregate `to` never copies out through a borrow.
    bool canCopyOutPlain(const ResolvedType& from,
                         const ResolvedType& to) const;
    // True when `target = value` with `target: ref mut T`
    // writes through the borrow into the owner's slot
    // instead of rebinding the carrier: the value is a `T`
    // (owned/plain replacement, old pointee dropped exactly
    // once) or a `ref`/`ref mut` view of a plain `T` copying
    // out (the swap form `a = b`). An explicit `ref mut`
    // borrow creation on the right (`a = ref mut y`) is a
    // rebind/acquisition, never a write-through, so callers
    // pass that form in `explicitMutableBorrow`. An owned
    // value behind a borrow (`a = b` with `b: ref mut
    // String`) never writes through: copying it out would
    // move out of borrowed storage. Shared by sema,
    // ownership, and MIR lowering so the three layers
    // classify the same assignment identically.
    bool isRefMutWriteThrough(const ResolvedType& target,
                              const ResolvedType& value,
                              bool explicitMutableBorrow) const;
    // Pointee type `T` of a `ref mut T` carrier, with the
    // category the slot itself holds (Plain for plain data,
    // Owned otherwise): carrier adaptation stamps category
    // View on the whole type, which is the borrow's
    // category, not the pointee's. Nullopt when the
    // pointee itself holds borrowed storage (`Str`,
    // `Span`, a view shape, `Maybe[ref T]`, a scoped
    // view), whose replacement through a carrier would
    // need borrow-provenance adoption the write-through
    // path does not do.
    std::optional<ResolvedType> refMutPointeeType(
        const ResolvedType& target) const;
    // Declared type of a shape field or tuple projection on
    // `objectType`, instantiated at the object's type
    // arguments, without the view adaptation a read through
    // a borrowed owner carries (`h.s` through `ref mut
    // Holder` reads as `ref mut String`, but the field slot
    // itself holds `String`). Nullopt when the member is
    // not a field/projection of the object type.
    std::optional<ResolvedType> declaredFieldType(
        const ResolvedType& objectType,
        const std::string& field) const;
    const TargetSpec& targetSpec() const;
    // True when `type` implements `contract` (PRD section 22 points
    // 2-3): a manual or `@derive`d implementation, a builtin
    // `Show`/`Default` implementation, or the auto-derived
    // `Send`/`Sync` facts. Used by HIR/MIR/LIR tracking.
    bool typeImplementsContract(const ResolvedType& type, const std::string& contract,
                                const std::vector<BoundInfo>& bounds = {}) const;

private:
    ScopeTree scopes;
    TypeCatalog typeCatalog;
    AnalysisResult analysisResult;
    std::vector<Diagnostic> diagnostics;
    std::vector<Diagnostic> semanticWarnings;
    std::vector<ImportedBinding> importedBindings;
    TargetSpec target;
    // Compatibility edition of this unit's package and the
    // language version it targets (compat.h). An edition the
    // loader already validated is always known; the fallback
    // keeps a directly-constructed analyzer (fuzz harness) on
    // the current edition.
    std::string compatEdition = compat::currentEdition();
    compat::Version compatLanguageVersion =
        *compat::editionLanguageVersion(compat::currentEdition());
    // Compat use sites already reported, keyed by
    // line+name+code: one source line naming a dated API in
    // two positions (`val p: Old = Old { ... }`) is one use,
    // and a type node resolved twice by signature registration
    // and body analysis must not double-report.
    std::unordered_set<std::string> compatReportedUses;
    // > 0 inside a generated `@constructor` body/signature,
    // whose self-reference is not a user use of the shape.
    int compatSuppressionDepth = 0;
    // The shape/choice whose own fields/payloads are being
    // resolved: a self-reference there is the declaration
    // itself, not a use of a dated API.
    std::string compatSuppressedTypeName;
    // Dating metadata of this module's own shape/choice
    // declarations by name, collected before any type
    // resolution so a field naming a later-declared dated type
    // gates exactly like a forward reference anywhere else
    // (shapesByName fills in declaration order).
    std::unordered_map<std::string, compat::CompatMetadata>
        localCompatTypes;
    // Name of the module under analysis ("<unknown>" when unnamed,
    // matching MIR linkage symbols); qualifies local function identity.
    std::string currentModuleName = "<unknown>";
    const FnDecl* currentFunction = nullptr;
    const FunctionSignature* currentSignature = nullptr;
    const ExprStmt* implicitTailExpr = nullptr;
    // Return borrow-source equation of the body being
    // analyzed: the union of every explicit return and the
    // implicit tail. Several returns may name several
    // parameters; the equation is stored per declaration
    // and evaluated to its least fixpoint once every body
    // in the module is analyzed, so recursive and
    // forward-referenced callees contribute exactly the
    // parameters their own returns can reach.
    ViewSourceExpr currentViewReturnSources;
    bool currentViewReturnSeen = false;
    // First return/tail node of the body being analyzed, so
    // a fixpoint evaluation that proves a returned carrier
    // borrows an unproven input (a local owner forwarded
    // through a callee that returns that input) can still
    // point at the return that escapes it.
    const AstNode* currentViewReturnNode = nullptr;
    struct ViewReturnEquation {
        ViewSourceExpr sources;
        bool seen = false;
        const AstNode* node = nullptr;
        // Key into functionsByName ("name" / "Type.method")
        // whose signature the fixpoint rewrites.
        std::string signatureKey;
    };
    // Local carrier-returning declarations by identity.
    std::unordered_map<std::string, ViewReturnEquation>
        viewReturnEquations;
    // Implicit fn provenance store effects of the body
    // being analyzed: one symbolic equation per parameter
    // place the body may store a closure/carrier into
    // (directly, through a field/index, or by forwarding
    // to a callee whose own store effect composes), plus
    // the local places a forwarding store may have
    // filled, keyed by binding key, so a later return or
    // parameter store of that local unions the forwarded
    // sources in. Evaluated with the return equations in
    // refineViewReturnSummaries.
    struct StoreForward {
        std::string calleeIdentity;
        size_t targetParam = 0;
        std::vector<ViewSourceExpr> inputs;
        std::vector<std::string> inputLocalKeys;
        const AstNode* node = nullptr;
        // Bound contract dispatch (`t.arm()` inside a
        // generic body): the implementation is known
        // only at instantiation, so the forward carries
        // the contract and receiver pattern and the
        // per-call specialization resolves the admitted
        // implementation's exact effect. The generic
        // evaluation stays conservative over every
        // input, self included: an implementation may
        // store a closure borrowing its own sibling
        // field (integrasi42 audit2).
        std::string contractName;
        std::string contractIdentity;
        std::string methodName;
        std::optional<ResolvedType> receiverType;
        std::vector<ResolvedType> contractArgs;
        // Type arguments of a generic callee at this
        // call (`run_arm[Holder](h)` inside a concrete
        // helper, `run_arm[T](v)` inside a generic
        // one): composing the forward must
        // re-evaluate the callee's equation at these
        // bindings, or a dispatch inside the callee
        // stays unresolved and the wrapper's effect
        // is unproven, which ownership adoption then
        // cannot guard as a self-store (integrasi43
        // audit).
        std::vector<ResolvedType> calleeTypeArgs;
        // Place of the target input inside its root
        // binding (`ref mut h.fs` forwards at path
        // `fs`), when the root is a plain owned/parameter
        // binding and the descent is member/index only.
        // Nullopt when the root is an alias/carrier whose
        // ultimate place this summary cannot name: the
        // composed store place stays unknown.
        std::optional<std::vector<std::string>>
            targetPlacePath;
    };
    struct StoreEffectEquation {
        ViewSourceExpr sources;
        std::vector<std::string> sourceLocalKeys;
        std::vector<StoreForward> forwards;
        const AstNode* node = nullptr;
        // Direct-store slots inside the target parameter
        // (see StoreEffect::placePaths). Nullopt once any
        // direct store could not name its slot; an empty
        // set means no direct store recorded yet, so the
        // place is decided by the forwards alone.
        std::optional<std::set<std::vector<std::string>>>
            placePaths = std::set<std::vector<std::string>>{};
    };
    std::map<size_t, StoreEffectEquation>
        currentStoreEffectEquations;
    std::unordered_map<std::string, ViewSourceExpr>
        currentLocalStoreSources;
    std::unordered_map<std::string,
                       std::vector<std::string>>
        currentLocalStoreSourceKeys;
    std::unordered_map<std::string,
                       std::vector<StoreForward>>
        currentLocalStoreForwards;
    // Direct-store slots inside each local container,
    // keyed by binding key (nullopt = a store could not
    // name its slot).
    std::unordered_map<
        std::string,
        std::optional<std::set<std::vector<std::string>>>>
        currentLocalStorePlacePaths;
    std::vector<std::string> currentReturnedLocalKeys;
    struct StoreEffectRecord {
        std::map<size_t, StoreEffectEquation> effects;
        std::unordered_map<std::string, ViewSourceExpr>
            localSources;
        std::unordered_map<std::string,
                           std::vector<std::string>>
            localSourceKeys;
        std::unordered_map<std::string,
                           std::vector<StoreForward>>
            localForwards;
        std::unordered_map<
            std::string,
            std::optional<std::set<std::vector<std::string>>>>
            localPlacePaths;
        std::vector<std::string> returnedLocalKeys;
    };
    std::unordered_map<std::string, StoreEffectRecord>
        storeEffectEquations;
    // Borrow-from-temporary checks deferred until call
    // return summaries are specialized per instantiation:
    // a temporary passed to a generic/contract dispatch
    // whose resolved implementation never returns it is
    // legal, and that subset is only known once every body
    // (and the implementation it resolves to) is analyzed.
    // The check is re-run after specialization with the
    // per-call signatures; a still-borrowed temporary
    // reports the same CAT0114 at the same node.
    struct PendingTemporaryBorrow {
        const Expr* expr = nullptr;
        const AstNode* node = nullptr;
        std::string message;
        // Return node whose equation-escape diagnostic this
        // pending check replaces, so refine does not report
        // the same escape twice.
        const AstNode* suppressNode = nullptr;
    };
    std::vector<PendingTemporaryBorrow> pendingTemporaryBorrows;
    int loopDepth = 0;
    int rawDepth = 0;
    // > 0 while analyzing a branch/loop/short-circuit operand
    // whose assignments may not execute; a carrier assignment
    // there merges sources instead of replacing them.
    int conditionalDepth = 0;
    // True only while resolving a `foreign c` signature, where the
    // `raw CStr` spelling is legal; everywhere else it is rejected.
    bool inForeignSignature = false;
    // True only while resolving contract or implements method
    // signatures, where `Self` names the implementing type;
    // everywhere else (including method bodies, where the
    // concrete type is known) the spelling is rejected by name
    // in resolveTypeNode.
    bool selfTypeAllowed = false;
    // Set only while analyzing a call that is itself an expression
    // statement (or a Unit function tail); consumed by that call so
    // nested calls never inherit statement context. Arena.reset is a
    // statement, not a value.
    bool statementCallPending = false;
    // Deferred bare-case expressions awaiting their sibling /
    // generic-binding expected type, keyed by the expression
    // node; registered by analyzeIfExpr / analyzePickExpr /
    // analyzeGenericCall and by a collection literal without
    // an expected element type (its sibling elements are the
    // determining pool), intercepted in analyzeExpr, resolved
    // (and erased) by the registering frame.
    std::unordered_map<const Expr*, DeferredBareCaseExpr>
        deferredBareCaseExprs;
    // The static ident currently analyzed as a `take()` receiver;
    // every other direct use of a static with mutating methods is
    // rejected so `take()` stays the sole exclusive-access path.
    const Expr* staticTakeReceiver = nullptr;
    // Generic context of the function or method body under analysis
    // (PRD section 22 points 1-2): its type parameters and contract
    // bounds. Method calls and operators on a parameter resolve
    // through these bounds at the definition, never at the call
    // site. Empty outside a generic declaration.
    std::vector<std::string> currentTypeParams;
    std::vector<BoundInfo> currentBounds;
    int nextScanBindingIdentity = 0;
    int nextLocalBindingIdentity = 0;
    std::vector<std::string> activeNamedScopes;
    int lexicalScopeDepth = 0;
    std::vector<NamedBorrowScope> namedBorrowScopes;

    // Tutor tail for an undefined name: a did-you-mean over the
    // visible names when one is close, else how a name becomes
    // visible. No spelling is special-cased.
    std::string undefinedNameHint(const std::string& name);
    // Every semantic diagnostic carries its explicit CAT01xx
    // category code (docs/compiler/diagnostic-codes.md); there is
    // no default, so a new reporting site must choose a category.
    void reportError(const std::string& msg, const char* code);
    void reportError(const SourceSpan& span, const std::string& msg, const char* code);
    void reportError(const AstNode* node, const std::string& msg, const char* code);
    void reportWarning(const AstNode* node, const std::string& msg, const char* code);
    void reportWarning(const SourceSpan& span, const std::string& msg, const char* code);
    // Gate one use of a dated API (`@since`/`@deprecated`)
    // against this unit's edition: newer than the edition
    // targets is CAT0120, at/after `removed_in` is CAT0121,
    // deprecated is the CAT0118 warning naming the replacement
    // and removal version. `displayName` is the name as written
    // at the use site.
    void checkCompatUse(const SourceSpan& span,
                        const std::string& displayName,
                        const compat::CompatMetadata& metadata);
    void warnNonTailValueExpression(const Stmt* stmt, bool isDiscardedTail = false);
    void enterSemanticScope();
    void exitSemanticScope();
    bool enterNamedBorrowScope(const std::string& name, const SourceSpan& span, bool isFormalParameter = false);
    void exitNamedBorrowScope();
    const NamedBorrowScope* lookupNamedBorrowScope(const std::string& name) const;
    bool validateScopedViewType(const ResolvedType& type, const AstNode* node, std::string_view context);
    bool validateAnchorPayloadType(const ResolvedType& type, const AstNode* node, std::string_view context);
    bool validateArenaPayloadType(const ResolvedType& type, const AstNode* node);
    // True when dropping a value of `type` has an observable
    // effect. Pool[T, N] follows its payload T (ratified design decision static
    // decision): Pool[Node, N] with a plain Node needs no drop,
    // Pool[String, N] does. Classification follows the API, not
    // the inline-storage implementation.
    bool typeNeedsDrop(const ResolvedType& type, std::vector<NominalExpansion>& visiting,
                       std::unordered_map<std::string, bool>& memo, int& taints) const;
    bool validateArenaTypesInType(const ResolvedType& type, const AstNode* node);
    // Every spelled Array[T, N] re-checked against the full
    // analysis so shape/choice/Maybe/Result element strides (which
    // the type catalog cannot resolve) still overflow-check.
    // Reports each distinct overflowing Array type once.
    bool validateArrayLayoutSizesInType(const ResolvedType& type, const SourceSpan& span);
    std::unordered_set<std::string> reportedArrayLayoutOverflows;
    // Every named root symbol a scoped view value may borrow
    // from (all merge branches / summary sources), or nullopt
    // when provenance is unknown. A known empty list is a
    // static value.
    std::optional<std::vector<const Symbol*>>
    resolveBorrowSourceSymbols(const Expr* expr) const;
    bool validateScopedBorrowSource(const Expr* expr, const ResolvedType& targetType, const AstNode* node, std::string_view context);
    void registerPrelude();
    void registerImports(const ModuleDecl* module);
    void declareTopLevel(const ModuleDecl* module);
    void resolveTopLevelTypes(const ModuleDecl* module);
    void validateContractImplementation(const ImplementsDecl& impl, const std::unordered_map<std::string, FunctionSignature>& implMethods, const ResolvedType& targetType);
    // Contract machinery (PRD section 22 points 1-3), in
    // sema_contracts.cpp: builtin Show/Default/Send/Sync, bound
    // validation, satisfaction (manual/derived/builtin/auto),
    // orphan + overlap, and `@derive` registration/field checks.
    void registerBuiltinContracts();
    std::vector<BoundInfo> resolveBounds(
        const std::vector<TypeBound>& bounds,
        const std::vector<std::string>& typeParams,
        const SourceSpan& span,
        const std::string& context);
    bool satisfiesContract(
        const ResolvedType& type,
        const std::string& contract,
        const std::vector<ResolvedType>& contractArgs,
        const std::vector<BoundInfo>& activeBounds,
        const std::string& contractIdentity = "",
        int depth = 0) const;
    bool satisfiesSendSync(const ResolvedType& type, const std::string& contract,
                           const std::vector<BoundInfo>& activeBounds,
                           std::vector<std::string>& visiting) const;
    // Memoizing wrappers for the contract walks below: a
    // two-field generic (`Pair[T] { a: T, b: T }` nested)
    // reaches the same subterm through both fields, and
    // re-walking it per field cost 2^depth in `claw check`.
    bool satisfiesContractMemo(
        const ResolvedType& type, const std::string& contract,
        const std::vector<ResolvedType>& contractArgs,
        const std::vector<BoundInfo>& activeBounds,
        const std::string& contractIdentity, int depth,
        std::unordered_map<std::string, bool>& memo) const;
    bool satisfiesContractInner(
        const ResolvedType& type, const std::string& contract,
        const std::vector<ResolvedType>& contractArgs,
        const std::vector<BoundInfo>& activeBounds,
        const std::string& contractIdentity, int depth,
        std::unordered_map<std::string, bool>& memo) const;
    bool satisfiesSendSyncMemo(
        const ResolvedType& type, const std::string& contract,
        const std::vector<BoundInfo>& activeBounds,
        std::vector<std::string>& visiting,
        std::unordered_map<std::string, bool>& memo, int& taints) const;
    bool satisfiesSendSyncInner(
        const ResolvedType& type, const std::string& contract,
        const std::vector<BoundInfo>& activeBounds,
        std::vector<std::string>& visiting,
        std::unordered_map<std::string, bool>& memo, int& taints) const;
    void checkBoundChecks(const std::vector<BoundCheck>& checks, const AstNode* node,
                          const std::string& context);
    // Tutor for a type with no Show/Default: the builtin tutor
    // (builtinNoShowDefaultHint), extended through a user
    // shape/choice's fields/payloads so a derived or generic
    // type blocked by a nested Set/Map/Queue (or Id/Arena/Pool)
    // names that blocker's scan/len (or get) tutor instead of
    // suggesting `@derive` on a type that already derives, or
    // an `implements` the orphan rule would reject across
    // modules. Empty when no builtin blocker is inside.
    std::string noShowDefaultHint(const ResolvedType& type,
                                  const std::string& contract) const;
    std::string noShowDefaultHint(const ResolvedType& type,
                                  const std::string& contract,
                                  std::vector<std::string>& visiting,
                                  std::unordered_set<std::string>& explored,
                                  int& taints) const;
    void registerContractImpl(ContractImplInfo impl, const AstNode* node);
    void registerDerives(const ModuleDecl* module);
    void validateDeriveFields(const ModuleDecl* module);
    std::optional<MethodSignature> contractMethodSignature(
        const ResolvedType& receiverType, const std::string& methodName) const;
    // Set/Map key gate (ratified design decision, 2026-12-24): a key type must
    // implement both builtin `Hash` and `Equal` wherever a
    // Set/Map is constructed or a key method is called. Reports
    // one CAT0109 naming every missing contract with the
    // derive/implements (or Float) tutor; true when both hold.
    bool validateCollectionKeyType(const ResolvedType& keyType,
                                   const AstNode* node,
                                   const std::string& context);
    // One key-gate diagnostic per (function, key type, context):
    // construction and the following method call would otherwise
    // report the identical missing contracts twice.
    std::unordered_set<std::string> reportedCollectionKeyGates;
    // Generic function calls (inference, explicit type arguments,
    // bound proofs, instantiation recording) and associated
    // `Type.default()` calls; in sema_generic_calls.cpp. Each
    // returns true when it fully handled the call.
    bool analyzeGenericCall(CallExpr* call, const FunctionSignature& signature,
                            const ResolvedType* expectedType, ResolvedType& type);
    bool analyzeDefaultCall(CallExpr* call, ResolvedType& type);
    // Type-path calls (`Point.new(...)`, `Measurable.measure(...)`);
    // in sema_typepath_calls.cpp. Returns true when the call was
    // rejected as a receiver method without a receiver; otherwise
    // `signature` holds the associated function, if one exists.
    bool analyzeTypePathCall(CallExpr* call, const std::string& objectName,
                             const std::string& memberName,
                             SymbolKind objectKind,
                             const FunctionSignature*& signature,
                             ResolvedType& type);
    // Bare names as values (in sema_bare_names.cpp): a choice,
    // contract, shape, module, builtin type/contract, or named
    // function read where a value is expected, a member read
    // through such a name, a spelled instantiation, or a call
    // of such a name is rejected with a tutor hint naming the
    // one legal spelling. Each returns true when it rejected.
    bool rejectBareNameValue(IdentExpr* ident,
                             const std::shared_ptr<Symbol>& sym,
                             ResolvedType& type);
    bool rejectBareVariantValue(IdentExpr* ident, ResolvedType& type);
    // Bare-case sibling/generic inference (in
    // sema_bare_names.cpp): one rule with the annotation,
    // return, concrete-argument, and comparison-operand forms
    // -- a bare case is constructed where its expected type is
    // already determined, here by the unique sibling-branch
    // type or generic binding that declares the case. Register
    // returns true when the expression holds a bare case in an
    // expected-type position; analyzeExpr then defers it
    // (tryDefer) instead of rejecting it, and the frame
    // resolves it once against `candidates` (distinct sibling
    // types, or the one substituted generic parameter type).
    // `context` names the determining side for the mismatch
    // tutor ("sibling" or "generic").
    std::vector<std::string> bareCaseNamesInExpectedPosition(
        Expr* expr) const;
    bool bareCaseCandidateDetermines(
        Expr* expr, const std::vector<std::string>& caseNames,
        const ResolvedType& candidate) const;
    bool deferredBareCaseHasDeterminingCandidate(
        Expr* expr, const std::vector<ResolvedType>& candidates) const;
    // A deferred construct whose own inner sibling already
    // determines its type (an if/pick with a concrete branch
    // tail, or a payload/element/argument of one): resolving
    // it first lets its type determine the other deferred
    // siblings/arguments, whatever their order.
    bool deferredBareCaseSelfDetermining(Expr* expr);
    bool registerDeferredBareCase(Expr* expr, size_t index);
    bool tryDeferBareCaseExpr(Expr* expr,
                              const ResolvedType* expectedType,
                              bool valueRequired);
    bool deferredBareCaseEncountered(const Expr* expr) const;
    void eraseDeferredBareCase(const Expr* expr);
    ResolvedType resolveDeferredBareCase(
        Expr* expr, const std::vector<ResolvedType>& candidates,
        std::string_view context);
    // Resolve the deferred branch tails of one value if/pick
    // against the non-deferred sibling branch types, writing
    // each result back into `branchTypes` (an unresolved tail
    // becomes Never for unification when a concrete sibling
    // exists, so its CAT0116 root error never swallows a
    // sibling mismatch whatever the branch order). The same
    // resolution serves one collection-literal position pool
    // (vec/array/set elements, map keys, map values) with
    // context "collection": the sibling elements determine
    // the element type, and an unresolved element stays
    // unknown instead of Never so element-type inference
    // never adopts it or reports a second mismatch.
    void resolveDeferredBranchTails(
        const std::vector<Expr*>& tails,
        std::vector<ResolvedType>& branchTypes,
        std::string_view context = "sibling");
    // Bare-case scrutinee inference (in sema_bare_names.cpp):
    // a pick scrutinee (or try operand) holding a bare case
    // in an expected-type position takes its expected choice
    // type from the branch patterns (or, for `try`, the
    // Result the statement itself names) when that determines
    // exactly one visible choice consistent with the
    // scrutinee; generic type arguments are bound from
    // nested patterns and the payload arguments, before and
    // after the one analysis of the scrutinee. Ambiguous,
    // undetermined, or pattern-less forms keep the ordinary
    // CAT0116 tutor, a local variable of the same name keeps
    // its meaning, and a scrutinee case of another choice is
    // a CAT0101 mismatch naming both sides. Both entry
    // points return the picked/operand type.
    enum class BareCaseWalk { Prebind, Postbind, Apply };
    std::vector<std::pair<std::string, const ChoiceInfo*>>
    visibleBareCaseChoices() const;
    std::vector<std::pair<std::string, const ChoiceInfo*>>
    bareCaseOwners(const std::string& caseName) const;
    ResolvedType bareCaseChoiceType(
        const std::string& name, const ChoiceInfo* info) const;
    IdentExpr* bareCaseHead(Expr* expr, bool& shadowed) const;
    void walkBareCaseExpected(ResolvedType& slot, Expr* expr,
                              BareCaseWalk mode);
    void prebindBareCasePattern(ResolvedType& slot,
                                PickPattern* pattern);
    bool checkInferredBareCaseType(
        Expr* expr, const std::string& caseSpelled,
        const std::string& choiceName, const ChoiceInfo* info,
        const ResolvedType& type, bool tryContext);
    ResolvedType analyzePickScrutinee(
        Expr* scrutinee, std::vector<PickBranch>& branches);
    ResolvedType analyzeTryOperand(
        Expr* operand, const ResolvedType* declaredOkType,
        bool autoPropagate);
    // Bare-case context determination (in sema_bare_names.cpp):
    // the same expected-type rule at the remaining positions
    // whose context can prove one type -- a method receiver
    // (the method, its arity, its arguments, and the expected
    // result select among the choices declaring the case), a
    // closure body/return (the expected `fn` type, a sibling
    // closure/return, or a generic binding), the left operand
    // of `is` (the variant tag), both operands of a comparison
    // or operator method, and a `Show` position (`println`,
    // f-string interpolation). A candidate is only ever
    // constructed when the context selects exactly one fully
    // determined type; the case name's uniqueness alone never
    // determines it, an ambiguous context keeps one CAT0116
    // root naming the candidates, a sole candidate whose
    // method/tag/argument disagrees keeps the ordinary precise
    // diagnostic for that disagreement, and a local variable
    // of the same name always wins. Candidate generation and
    // type peeking are pure: the expression is still analyzed
    // exactly once, against the determined type.
    std::vector<ResolvedType> bareCaseConstructCandidates(
        Expr* expr) const;
    std::optional<ResolvedType> peekBareCaseExprType(
        Expr* expr) const;
    bool bareCaseExprShadowed(Expr* expr) const;
    // Analyze a method-call receiver, determining a bare-case
    // receiver from the method context when it proves one
    // type. `handledError` is set when an ambiguous or
    // undetermined receiver already reported its one root
    // error (receiver and arguments analyzed in suppressed
    // form), so the caller must not resolve the method again.
    ResolvedType analyzeMethodReceiver(
        CallExpr* call, MemberExpr* member,
        const ResolvedType* expectedType, bool& handledError);
    // `value is variant` with a bare-case left operand: the
    // tag and the case jointly determine the choice.
    ResolvedType analyzeIsExpr(BinaryExpr* binary);
    // A bare case in a `Show` position: the contract selects
    // among the declaring choices. Returns true when it
    // handled the expression (determined, ambiguous, or a
    // sole candidate without `Show` analyzed for the ordinary
    // diagnostic); false leaves plain analysis in place.
    bool analyzeBareCaseShowContext(Expr* expr,
                                    ResolvedType& type,
                                    bool printContext);
    // A condition operand: a sole bare-case candidate is
    // analyzed as its choice so the Bool mismatch names it, an
    // ambiguous one reports one CAT0116 root, and a call
    // condition receives the Bool expected result so a method
    // receiver can be selected by it.
    ResolvedType analyzeConditionExpr(Expr* expr);
    // Preset expected type for a bare-case operand of a
    // binary/unary/index/scan context whose own type is
    // already fixed (Bool, USize, an operator method's
    // parameter): the sole construct candidate, or nullopt
    // with `ambiguous` set when several candidates remain
    // (the caller reports one CAT0116 root through
    // reportBareCaseAmbiguous and analyzes with the first).
    std::optional<ResolvedType> bareCaseSoleCandidate(
        Expr* expr, bool& ambiguous) const;
    void reportBareCaseAmbiguous(
        Expr* expr, const std::vector<ResolvedType>& candidates,
        const std::string& contextPhrase);
    // A bare-case operand of a context that itself rejects
    // every candidate type (unary operator, borrow target,
    // index value, scan iterable, range bound): a sole
    // candidate is analyzed as its type so the ordinary
    // mismatch names it, several candidates keep one
    // CAT0116 root. Returns true when handled. Never used
    // where the sole candidate would be accepted merely
    // because its case has one owner.
    bool analyzeBareCaseOperand(Expr* expr, ResolvedType& type,
                                const std::string& contextPhrase);
    // Result-position expressions of a closure body (explicit
    // returns plus the block tail, or the body expression),
    // for bare-case collection and return-sibling inference.
    static void collectClosureResultExprs(
        ClosureExpr* closure, std::vector<Expr*>& out);
    // A bare-case construct with no determining context at
    // all (an unannotated binding): one CAT0116 root naming
    // the determined-by-nothing type to annotate, instead of
    // a cascade per nested case. Returns true when handled.
    bool analyzeBareConstructWithoutContext(Expr* expr,
                                            ResolvedType& type);
    bool rejectBareMemberValue(MemberExpr* member, ResolvedType& type);
    bool rejectBareIndexValue(IndexExpr* index, ResolvedType& type);
    bool rejectBareNameCall(CallExpr* call, ResolvedType& type);
    void validateNamedLayouts(const ModuleDecl* module);
    void validateNameCasing(const ModuleDecl* module);
    bool validateOwnedLayoutDependency(const std::string& rootName, const ResolvedType& type, const SourceSpan& span, std::vector<NominalExpansion>& stack);

    // Indirect whole-value replacement inside a
    // builtin `Drop` body (helper/method/alias/
    // closure/unknown callee) reports the direct
    // form's CAT0109; see sema_drop_replace.cpp.
    void checkDropWholeReplacement(
        const ModuleDecl* module);
    void analyzeDecl(Decl* decl);
    void analyzeFnDecl(FnDecl* fn, const std::string& receiverTypeName = "");
    void analyzeShapeDecl(ShapeDecl* shape);
    void analyzeChoiceDecl(ChoiceDecl* choice);

    // Statement-context blocks discard their tail value; only a
    // function body treats the tail as the implicit return value.
    void analyzeBlock(BlockStmt* block, bool tailIsDiscarded = true);
    ResolvedType analyzeBlockValue(BlockStmt* block, const ResolvedType* expectedType);
    void validateInferredIntegerLiteral(const Expr* expr, const std::string& targetName);
    // Validates one pick pattern tree against the type at its
    // position (PRD section 4), resolving bare names to variant tags
    // where the type is a choice declaring them, and collects the
    // binding nodes with their payload types in source order.
    bool validatePickPattern(
        PickPattern* pattern,
        const ResolvedType& type,
        const std::string& path,
        bool topLevel,
        std::vector<std::pair<PickPattern*, ResolvedType>>& bindings,
        bool borrowed = false);
    // Shared branch analysis for pick expressions and statements:
    // pattern validation, exhaustiveness/unreachable checks over the
    // pattern matrix, binding definition, and branch bodies. Returns
    // branch value types when `valueRequired`.
    std::vector<ResolvedType> analyzePickBranches(
        std::vector<PickBranch>& branches,
        Expr* scrutinee,
        const SourceSpan& ownerSpan,
        const ResolvedType& pickedType,
        const ResolvedType* expectedType,
        bool valueRequired);
    // Binding pattern in a non-choice pick position (`pick x { y { ... } }`):
    // rewrites the branch to the catch-all with `val y = x` at the top of
    // its body, so ownership and lowering see an ordinary binding. Returns
    // true when the branch was a binding-style branch (rewritten, or
    // rejected with a tutor diagnostic); false for variant/tuple/wildcard
    // branches and for choice or unknown scrutinees.
    bool preparePickBindingBranch(PickBranch& branch, Expr* scrutinee, const ResolvedType& pickedType);
    ResolvedType unifyBranchTypes(
        const AstNode* owner,
        const std::vector<ResolvedType>& branchTypes,
        const ResolvedType* expectedType,
        std::string_view construct);
    void applyBlockTailType(BlockStmt* block, const ResolvedType& type);
    void analyzeStmt(Stmt* stmt);
    ResolvedType analyzeExpr(
        Expr* expr,
        const ResolvedType* expectedType = nullptr,
        bool allowNegativeIntegerMagnitude = false,
        bool valueRequired = true,
        // Span of the unary '-' when allowNegativeIntegerMagnitude,
        // so a negated-literal range error underlines `-1`, not `1`.
        SourceSpan negatedSpan = {});
    // Per-node-kind helpers split out of analyzeExpr so a
    // recursion level carries only that kind's locals (the
    // monolithic -O0 frame overflowed the stack on legal
    // deep chains). Each returns true when it took the
    // branch's early return (exprTypes already recorded);
    // false falls through to analyzeExpr's shared tail.
    bool analyzeTupleExpr(TupleExpr* tupleExpr, Expr* expr,
                          const ResolvedType* expectedType,
                          ResolvedType& type);
    bool analyzeArrayExpr(ArrayExpr* arrayExpr, Expr* expr,
                          const ResolvedType* expectedType,
                          ResolvedType& type);
    bool analyzeShapeInitExpr(ShapeInitExpr* shapeInit, Expr* expr,
                              const ResolvedType* expectedType,
                              ResolvedType& type);
    bool analyzeIdentExpr(IdentExpr* ident, Expr* expr,
                          const ResolvedType* expectedType,
                          ResolvedType& type);
    bool analyzeIndexExpr(IndexExpr* index, Expr* expr,
                          const ResolvedType* expectedType,
                          ResolvedType& type);
    bool analyzeBorrowExpr(BorrowExpr* borrow, Expr* expr,
                           const ResolvedType* expectedType,
                           ResolvedType& type);
    bool analyzeUnaryExpr(UnaryExpr* unary, Expr* expr,
                          const ResolvedType* expectedType,
                          ResolvedType& type);
    bool analyzeBinaryExpr(BinaryExpr* binary, Expr* expr,
                           const ResolvedType* expectedType,
                           ResolvedType& type);
    bool analyzeRangeExpr(BinaryExpr* binary, Expr* expr,
                          const ResolvedType* expectedType,
                          ResolvedType& type);
    bool analyzeInExpr(BinaryExpr* binary, Expr* expr,
                       const ResolvedType* expectedType,
                       ResolvedType& type);
    void analyzeBareBinaryOperands(BinaryExpr* binary,
                                   bool isComparison,
                                   const ResolvedType* operandExpected,
                                   ResolvedType& leftType,
                                   ResolvedType& rightType);
    void analyzeBinaryOperands(BinaryExpr* binary,
                               const ResolvedType* expectedType,
                               bool& isLogical, bool& isComparison,
                               const ResolvedType*& operandExpected,
                               ResolvedType& leftType,
                               ResolvedType& rightType);
    bool analyzeBinaryResult(BinaryExpr* binary, Expr* expr,
                             bool isLogical, bool isComparison,
                             const ResolvedType* operandExpected,
                             ResolvedType& leftType,
                             ResolvedType& rightType,
                             ResolvedType& type);
    bool analyzeMemberExpr(MemberExpr* member, Expr* expr,
                           const ResolvedType* expectedType,
                           ResolvedType& type);
    void analyzeMemberResult(MemberExpr* member,
                             const ResolvedType& objectType,
                             ResolvedType& type);
    ResolvedType analyzeIfExpr(IfExpr* ifExpr, const ResolvedType* expectedType, bool valueRequired);
    // Closure / f-string (PRD section 22 points 10-11), implemented
    // in sema_closure_fstring.cpp.
    ResolvedType analyzeClosureExpr(ClosureExpr* closure, const ResolvedType* expectedType);
    // A borrow-capture closure value (Fn type, View category) may
    // be bound and called locally, but storing it -- into a
    // collection, an Arena/Pool, a choice payload, a literal
    // element -- is an escape however near the owner is: the
    // `fn(A) -> R` type does not distinguish borrow from move
    // captures, so the stored value could be called after the
    // captured owner is gone. Reports CAT0114 (the view/scope
    // family, like the shape-field store) when `valueType` is a
    // borrow-capture closure; a no-op for move/non-capturing
    // closures and every other type. `storedWhere` completes
    // "cannot be stored ..." (for example "in a Vec with
    // `push(...)`"). Escapes sema cannot see (a callee storing
    // its closure parameter) reject at native admission as a
    // coded CAT0202 diagnostic instead.
    void reportBorrowClosureStore(
        const Expr* value, const ResolvedType& valueType,
        const std::string& storedWhere);
    // Flow-current Fn category state (see FnCategoryState):
    // snapshot the visible Fn-carrying symbols, restore a
    // snapshot, or join branch-end states into the symbols
    // (View > Owned > Plain; `includeEntry` when a path may
    // skip every branch, an empty `ends` when every branch
    // terminates). copyFnCategories stamps a value's exact
    // category tree onto a structurally matching target type
    // (binding initializer, plain assignment rebind);
    // joinFnCategoryTree joins one branch type's Fn categories
    // into a unified branch type. A `ref`/`ref mut` carrier
    // target is never restamped: it views the slot, it is not
    // the slot. Implemented in sema_closure_fstring.cpp.
    FnCategoryState snapshotFnCategories();
    void restoreFnCategories(const FnCategoryState& state);
    void joinFnCategories(
        const FnCategoryState& entry,
        const std::vector<FnCategoryState>& ends, bool includeEntry);
    static void copyFnCategories(
        ResolvedType& target, const ResolvedType& source);
    static void joinFnCategoryTree(
        ResolvedType& common, const ResolvedType& branch);
    ResolvedType analyzeFStringExpr(FStringExpr* fstring);
    // Declared `fn(A) -> R` signature of a closure stored in the
    // member's shape/tuple field, or nullopt when the member is
    // not a closure field (sema_closure_fstring.cpp).
    std::optional<ResolvedType> closureFieldType(
        const MemberExpr* member, const ResolvedType& receiverType);
    bool typeHasShow(const ResolvedType& type) const;
    ResolvedType analyzePickExpr(PickExpr* pickExpr, const ResolvedType* expectedType, bool valueRequired);
    // Mengembalikan true bila cabang call mengambil early-return analyzeExpr
    // (tanpa mencatat exprTypes), persis perilaku sebelum split.
    bool analyzeCallExpr(CallExpr* call, const ResolvedType* expectedType, ResolvedType& type);
    // Ident-callee classification half of analyzeCallExpr
    // (sema_ident_calls.cpp): a returned value is the
    // early-return result, std::nullopt falls through to the
    // resolved-signature check.
    std::optional<bool> analyzeIdentCall(
        CallExpr* call, const ResolvedType* expectedType, ResolvedType& type,
        sema_detail::CallResolutionState& state,
        const std::function<bool(const ResolvedType&)>& finishClosureCall,
        bool statementCall);
    // Resolved-signature argument/result check half of
    // analyzeCallExpr (sema_resolved_calls.cpp).
    void analyzeResolvedCall(CallExpr* call, const ResolvedType* expectedType,
                             ResolvedType& type,
                             sema_detail::CallResolutionState& state,
                             bool statementCall, bool isBuiltinPrint,
                             const IdentExpr* calleeIdent);
    ResolvedType resolveTypeNode(const TypeNode* node, const std::unordered_set<std::string>& localTypeParams);
    std::unordered_map<std::string, ResolvedType> buildTypeBindingsChecked(
        const std::vector<std::string>& paramNames,
        const std::vector<ResolvedType>& argTypes,
        const std::string& context);
    ResolvedType instantiateGenericType(
        const ResolvedType& type,
        const std::vector<std::string>& paramNames,
        const std::vector<ResolvedType>& argTypes,
        const std::string& context);
    std::optional<MethodSignature> lookupMethodSignature(const ResolvedType& receiverType, const std::string& methodName,
        std::optional<size_t> argCount = std::nullopt) const;
    // Borrow-source expression of a carrier value, or
    // nullopt when provenance cannot be proven (a local
    // owner, a closure/foreign result, an untracked shape).
    std::optional<ViewSourceExpr> resolveViewSources(
        const Expr* expr) const;
    // Record one return value's sources into the current
    // body's equation; reports CAT0114 when they are unknown.
    void recordViewReturnSources(const Expr* value,
                                 const AstNode* node);
    // Record that `value` (a closure/carrier) is stored
    // into the place rooted at `target`: a parameter place
    // records a store effect equation, a static place is
    // CAT0202, a local place unions the sources into its
    // binding so a later return/store carries them.
    // Unknown provenance into a parameter/static place is
    // CAT0202 with the owning-capture tutor.
    void recordProvenanceStore(
        const Expr* target, const Expr* value,
        const AstNode* node,
        const std::vector<std::string>& slotSuffix = {});
    // Record the store effects of one call: forwarding to
    // a callee whose signature carries store effects
    // composes them onto the argument places; an unknown
    // callee (closure call, contract dispatch, foreign)
    // conservatively may store any fn/carrier argument
    // into any `ref mut` container argument.
    void recordCallStoreEffects(const CallExpr* call);
    // Evaluate every local return equation to its least
    // fixpoint and rewrite the signatures (and recorded
    // method-call signatures) with the exact may-sets.
    void refineViewReturnSummaries();
    // Re-evaluate every recorded generic/method/operator
    // call's return equation at its instantiation and
    // record the exact proven subset per call site.
    void specializeCallReturnSources();
    // Report CAT0114 for a carrier borrowing a temporary,
    // or defer the verdict when a dispatch inside the
    // expression may yet prove the temporary is not a
    // source. Returns true when an error was reported or
    // deferred (the caller treats the value as rejected
    // for control flow either way).
    bool checkBorrowFromTemporary(
        const Expr* expr, const AstNode* node,
        const std::string& message,
        const AstNode* suppressNode = nullptr);
    void recheckPendingTemporaryBorrows();
    // Declaration signature by module-qualified identity,
    // searching local/imported registrations and imported
    // module items. Nullptr when no such declaration is
    // visible in this module.
    const FunctionSignature* findSignatureByIdentity(
        const std::string& identity) const;
    // Evaluate a symbolic return equation under type
    // bindings (a declaration's own parameters for its
    // collapsed summary, concrete arguments for one call
    // instantiation), assumed bounds for generic receivers
    // that stay unresolved, and a sibling-equation registry.
    // Contract dispatch resolves to the one admitted
    // implementation and evaluates its equation; anything
    // unresolvable keeps the term's complete conservative
    // set. Nullopt when a selected input is unproven (the
    // result may borrow a local owner: an escape at a
    // return, a conservative keep at a call site).
    // `stable` is false only when the fixpoint cap was hit,
    // in which case no exact claim may be made either way.
    std::optional<ViewSourceEvaluation> evaluateViewSourceEquation(
        const ViewSourceExpr& expr,
        const std::unordered_map<std::string, ResolvedType>&
            bindings,
        const std::vector<BoundInfo>& assumedBounds,
        const std::unordered_map<std::string,
                                 ViewReturnEquationInfo>& registry,
        bool* stable = nullptr) const;
    bool canBorrowAsView(const ResolvedType& from, const ResolvedType& to) const;
    bool canPassArgumentType(Expr* expr, const ResolvedType& from, const ResolvedType& to) const;
    bool canBorrowExprAsRefMut(const Expr* expr) const;
    bool isRawAddressType(const ResolvedType& type) const;
    bool typeContainsBorrowedStorage(const ResolvedType& type) const;
    // True when a borrowed carrier is nested inside another
    // type constructor (Vec[Maybe[Span[T]]], Box[Str], ...):
    // only the tracked whole carriers may hold a borrow, and
    // generic substitution must not smuggle one into storage
    // whose owner no borrow token tracks.
    bool typeStoresBorrowedCarrier(const ResolvedType& type) const;
    void updateViewSource(Symbol& sym, const Expr* value);
    bool typeUsesOnlyNamedScope(const ResolvedType& type, std::string_view scopeName) const;
    bool typeContainsScopeName(const ResolvedType& type) const;
    bool typeIsMustUse(const ResolvedType& type) const;
    bool isImplicitTailExpr(const ExprStmt* stmt) const;
    bool isNamedScopeActive(std::string_view scopeName) const;
    bool symbolCanStoreNamedScope(const Symbol& symbol, std::string_view scopeName) const;
    ResolvedType bindFormalScopeName(const ResolvedType& type, std::string_view formalScope, std::string_view actualScope) const;
    bool bindSignatureScopes(
        const ResolvedType& expected,
        const ResolvedType& actual,
        const FunctionSignature& signature,
        std::unordered_map<std::string, std::string>& bindings,
        const AstNode* node);
    ResolvedType instantiateSignatureType(
        const ResolvedType& type,
        const std::unordered_map<std::string, std::string>& bindings) const;

    std::shared_ptr<Symbol> lookupSymbol(const std::string& name) const;
    void defineVariable(
        const std::string& name,
        const ResolvedType& type,
        bool isMutable,
        const std::string& duplicateMessage,
        const SourceSpan& duplicateSpan = {},
        std::optional<ViewSourceExpr> viewSources = std::nullopt,
        BindingStmt* bindingDecl = nullptr,
        std::string* backendBindingKeyOut = nullptr,
        BindingOrigin origin = BindingOrigin::Local);
    bool isConditionLike(const ResolvedType& type) const;
    bool blockDefinitelyTerminates(const BlockStmt* block) const;
    bool stmtDefinitelyTerminates(const Stmt* stmt) const;
};

} // namespace claw::frontend
