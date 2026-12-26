#pragma once

#include "claw_frontend/diagnostics/diagnostics.h"

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace claw::frontend {

struct TypeNode;
struct Expr;
struct CallExpr;
struct FnDecl;
struct BindingStmt;
struct TryStmt;
struct ScanStmt;
struct ModuleInfo;
struct ChoiceDecl;

enum class TypeCategory {
    Unknown,
    OpaqueExternal,
    Plain,
    Owned,
    View,
};

enum class SymbolKind {
    Variable,
    Function,
    Shape,
    Choice,
    Contract,
    Module,
};

enum class TypeLayoutKind {
    Unknown,
    Scalar,
    Pointer,
    Slice,
    Buffer,
    Aggregate,
    Tagged,
    OpaqueHandle,
    Template,
    View,
};

enum class AbiPassKind {
    Unknown,
    Void,
    Scalar,
    Direct,
    Indirect,
    Borrow,
};

enum class LinkageKind {
    Internal,
    Shared,
    Runtime,
    External,
};

struct ResolvedType {
    std::string name;
    std::string viewKind;
    std::string scopeName;
    std::string viewScope;
    std::vector<ResolvedType> params;
    TypeCategory category = TypeCategory::Unknown;
    bool isGeneric = false;
    std::string nominalIdentity;

    bool isUnknown() const;
    bool isOpaqueExternal() const;
    bool isPlain() const;
    bool isOwned() const;
    bool isView() const;
    std::string describe() const;
    // IR spelling: a nominal type renders as its module-qualified
    // identity ("src.left::Point") so same-named shapes/choices from
    // different modules stay distinct through MIR/LIR into the
    // backends, exactly like function symbols. Builtins and generic
    // parameters keep their bare spelling.
    std::string describeQualified() const;
    // Diagnostic spelling: describe() plus the defining module when
    // the type carries a nominal identity, so a mismatch between two
    // same-spelled types teaches instead of reading "expected Point,
    // got Point".
    std::string describeWithOrigin() const;
    // User-facing diagnostic spelling (integration batch 28): like
    // describe()/describeWithOrigin(), but the redundant `ref`
    // prefix on the already-borrowed view types `Str`/`Span`
    // is dropped -- a literal's type reads `Str`, and the type
    // the user spelled `Map[Str, Int32]` reads back as written,
    // not as the internal `Map[ref Str, Int32]`. describe()
    // itself keeps the `ref` spelling: it is the MIR/LIR type
    // protocol string the backends match on.
    std::string describeDiagnostic() const;
    std::string describeDiagnosticWithOrigin() const;
};

struct ShapeInfo {
    bool isViewShape = false;
    std::string scopeParamName;
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, ResolvedType> fields;
    std::vector<std::string> fieldOrder;
    // Fields declared `share` (PRD section 17: `share` is the only
    // visibility rule). A non-shared field is visible only in the
    // defining module, exactly like a non-shared method.
    std::unordered_set<std::string> sharedFields;
    // True when this copy arrived through an import, i.e. the shape
    // is defined in another module; field visibility is enforced
    // against `sharedFields` only then.
    bool isForeign = false;
    // Contracts derived with `@derive(Show, Default)` (PRD section
    // 22 point 3), in annotation order.
    std::vector<std::string> derivedContracts;
};

struct ChoiceVariantInfo {
    std::vector<ResolvedType> payloadTypes;
};

struct ChoiceInfo {
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, ChoiceVariantInfo> variants;
    std::vector<std::string> variantOrder;
    std::vector<std::string> derivedContracts;
};



struct SymbolLinkInfo {
    std::string symbol;
    std::string abi = "claw";
    LinkageKind linkage = LinkageKind::Internal;
    bool ffiStable = false;
};

// A `foreign c` signature declared in code (PRD section 22.6):
// the only typed external contract. Calls are confined to
// `raw { }` behind a safe wrapper; claw.toml never declares
// signatures.
struct ExternalCallableInfo {
    std::string dependencyRoot;
    std::string abi = "unknown";
    std::string linkageName;
};

// One resolved contract bound of a generic declaration:
// `with T: Show` (PRD section 22 point 1). `contractArgs` carries
// the contract's own type arguments, `T: Convert[Int32]`.
struct BoundInfo {
    std::string param;
    // Spelling in the defining module, kept for diagnostics. The
    // identity is the contract itself (`src.lib::Greeter`, or
    // `builtin::Show`): an import alias must neither create a
    // second contract nor let a same-spelled contract from another
    // module satisfy this bound.
    std::string contract;
    std::string contractIdentity;
    std::vector<ResolvedType> contractArgs;
};

// Symbolic borrow-source expression for one carrier value
// inside a defining body: the set of parameter indices
// (counting `self` as 0 for a method) the value may borrow
// from, plus call terms whose callee summary is not fixed
// yet (a local fn/method, possibly recursive or declared
// later). `unknown` means provenance cannot be proven (a
// local owner, a closure/foreign result); a known empty
// expression is a static/payload-less value borrowing no
// owner. Evaluating every local equation to its least
// fixpoint gives each signature its exact return may-set:
// a recursive return contributes only the parameters some
// base path actually returns, never every borrow input.
//
// A call term also records how the callee was dispatched,
// so the equation can be re-evaluated per instantiation:
// a generic callee carries its type-argument patterns in
// the enclosing declaration's type parameters, and a
// contract-bound dispatch (`h.maybe_view(other)` on
// `h: ref T` with `T: Viewer`, or the operator spelling
// `h + other`) carries the contract identity, the method,
// and the receiver/contract-argument patterns. At a
// concrete instantiation the one implementation the
// overlap rule admits is resolved and its own equation
// evaluated, so the subset that implementation actually
// returns replaces the conservative set. `fixedSources`
// is always that complete conservative may-set (every
// borrow-typed input, or a proven callee set): evaluation
// falls back to it whenever the dispatch cannot be
// resolved to a proven implementation equation, so a
// narrowed set is only ever claimed from a body proof.
// Field/index paths a borrow source is confined to,
// relative to the parameter root: an entry for parameter
// `i` means every borrow from `i` lies within one of
// those paths (`self.values.span()` is `{0: {{"values"}}}`),
// so mutating a disjoint field of the owner while the
// carrier lives is legal. No entry means the whole root
// may be borrowed (the conservative spelling every
// unproven source keeps).
using ViewSourcePaths =
    std::map<size_t, std::set<std::vector<std::string>>>;

struct ViewSourceExpr {
    bool unknown = false;
    std::set<size_t> params;
    ViewSourcePaths paramPaths;
    // Static Pool roots (`module::name`) this value may
    // exclusively claim through `take()`, directly or
    // through a forwarding call whose equation carries the
    // claim. A claim is not a parameter source: the static
    // lives for the whole program, so the collapsed may-set
    // stays empty, but the claim is exclusive -- a second
    // live claim of the same root conflicts exactly as a
    // second live `take()` handle does, even when the
    // returned view is downgraded to a shared `ref`. Without
    // naming the root, a `share fn claim() -> ref Pool`
    // returning a downgraded take handle looked like a
    // proven static return borrowing no owner, and two live
    // claims passed `check` to panic at runtime.
    std::set<std::string> staticClaims;
    struct CallTerm {
        std::string calleeIdentity;
        // One input expression per callee parameter index
        // (receiver first for a method); an unknown input
        // only poisons the result when the callee summary
        // actually selects that index.
        std::vector<ViewSourceExpr> inputs;
        std::vector<size_t> fixedSources;
        bool hasFixedSources = false;
        // Type arguments of a generic callee, as patterns
        // over the enclosing declaration's type parameters
        // (`grab[U]` inside a definition generic over `U`
        // records `[U]`; `grab[Holder]` records the
        // concrete type). Empty for a non-generic callee,
        // or when the arguments could not be derived --
        // evaluation then keeps the conservative set.
        std::vector<ResolvedType> calleeTypeArgs;
        // Contract-bound dispatch: the receiver pattern is
        // the referent type (`T` for `h: ref T`, `Box[T]`
        // for a field receiver), substituted with the
        // instantiation before the implementation is
        // resolved. The contract identity, not the
        // spelling, decides which implementation applies,
        // so two same-named contracts or two bounds
        // providing one method name never cross.
        bool isContractDispatch = false;
        std::string contractName;
        std::string contractIdentity;
        std::string methodName;
        std::optional<ResolvedType> receiverType;
        std::vector<ResolvedType> contractArgs;
    };
    std::vector<CallTerm> calls;
};

// One declaration's symbolic return equation, carried in
// an exported signature for every sibling declaration its
// equation references (a private generic helper an exported
// generic forwards to is not nameable by the importer, so
// its equation travels in the registry below instead of
// being resolved by name there).
struct ViewReturnEquationInfo {
    std::vector<std::string> typeParams;
    std::vector<BoundInfo> bounds;
    ViewSourceExpr sources;
    // Complete conservative may-set of the declaration,
    // the fallback when its equation cannot be evaluated
    // to a proven subset at some instantiation.
    std::vector<size_t> fallbackSources;
};

// One evaluated return equation: the parameter may-set
// plus the static Pool roots the value may exclusively
// claim (ViewSourceExpr::staticClaims, propagated through
// forwarding and resolved contract dispatch).
struct ViewSourceEvaluation {
    std::set<size_t> sources;
    ViewSourcePaths paramPaths;
    std::set<std::string> staticClaims;
    bool operator==(const ViewSourceEvaluation&) const = default;
};

// Union of two source expressions (branch merge, several
// returns, conditional rebind): may borrow from either.
ViewSourceExpr unionViewSources(ViewSourceExpr left,
                                const ViewSourceExpr& right);
// Evaluate a source expression against callee summaries by
// identity. Returns nullopt when a selected input or the
// expression itself is unknown.
std::optional<std::set<size_t>> evaluateViewSources(
    const ViewSourceExpr& expr,
    const std::unordered_map<std::string, std::set<size_t>>&
        calleeSources);

// Nested static-claim summary of a value that may hold
// a closure: for each place path inside the value
// ("" for the value itself, ".f" for a shape field,
// "[]" for an element/payload) and each call depth
// (1 = calling the value, 2 = calling what that call
// returns, ...), the static Pool roots a result at
// that depth is proven to exclusively claim, plus the
// symbolic parameter dependencies a function summary
// carries (depth key 0 = every depth; a dependency
// (path, i, delta) at depth d means the claims of
// input i's subvalue at `path`, at depth d + delta,
// flow here, the receiver counting
// as input 0). This is what lets a claim propagate
// through a maker returning a closure
// (`make_grabber()`, triple nesting), a generic or
// parameter forwarder (`identity[fn...](|| claim())`,
// `pass(maker)`), and a field (`holder.f`), instead
// of only a closure literal bound directly. Unknown
// provenance is never guessed: it poisons the summary
// and call results keep unknown provenance, exactly
// as a `fn` parameter did before.
//
// The summary lives in the signature (not only in the
// ownership checker) so an exported maker carries it
// across the module boundary: the workspace export
// walk derives it from the defining body, in the same
// deterministic form the local fixpoint computes, and
// the importer's ownership checker applies it at the
// call exactly as a local maker's summary. A bound
// dispatch whose implementation is not known yet
// (`x.make()` on `x: ref T` with `T: Maker`) rides as
// a dispatch term: the subvalue at `path` is the
// dispatch result's subvalue at `resultPath`, shifted
// by `depthDelta` call depths, and the importer
// resolves the one admitted implementation at the
// instantiation instead of guessing a root.
struct FnClaimSummary {
    struct DispatchTerm {
        std::string path;
        std::string resultPath;
        int depthDelta = 0;
        // 0 = every depth; otherwise the term only
        // contributes at this result depth (a parameter
        // dependency at one specific depth selected it).
        size_t onlyDepth = 0;
        // The term names the claim obtaining the
        // dispatch result makes (the implementation's
        // claim effects), not the returned value's
        // nested summary: a dispatch returning a view
        // that claims through the implementation.
        bool effect = false;
        std::string contractName;
        std::string contractIdentity;
        std::string methodName;
        ResolvedType receiverType;
        std::vector<ResolvedType> contractArgs;
        // One input summary per callee input, receiver
        // first when the method has `self`.
        std::vector<FnClaimSummary> inputs;
    };
    bool unknown = false;
    std::map<std::string,
             std::map<size_t, std::set<std::string>>>
        claims;
    // (place path inside the input, input index, depth
    // delta): the result subvalue at the map key path
    // claims what that input subvalue claims at the
    // shifted depth.
    std::map<std::string,
             std::map<size_t,
                      std::set<std::tuple<std::string, size_t,
                                          int>>>>
        paramDeps;
    std::vector<DispatchTerm> dispatches;
    bool hasClaims() const {
        for (const auto& [path, byDepth] : claims) {
            (void)path;
            for (const auto& [depth, roots] : byDepth) {
                (void)depth;
                if (!roots.empty()) {
                    return true;
                }
            }
        }
        return !dispatches.empty();
    }
    bool operator==(const FnClaimSummary& other) const;
    bool operator!=(const FnClaimSummary& other) const {
        return !(*this == other);
    }
};

// Claim effects of calling a declaration: the maximum
// number of simultaneously live exclusive claims of
// each static root (and of each symbolic input claim
// (i, delta): input i called delta depths deeper than
// the call itself) the body may hold at once. A maker
// that only returns a claiming closure has no effect;
// a callee handed a claiming closure and claiming
// through it twice while both results live has
// (0, 1) -> 2, so the importer rejects the second
// live claim at `check` even though the body is in
// another module, and a single claim through it
// conflicts with a claim the caller already holds
// live. Sequential claims after the first result's
// last use keep the maximum at 1: they stay legal to
// compile and panic by the take-once contract.
struct ClaimEffectSummary {
    bool unknown = false;
    std::map<std::string, size_t> rootLiveMax;
    // Keyed by (place path in the input, input index,
    // depth delta): a claim through `holder.f()` where
    // `holder` is input 0 is (".f", 0, 1).
    std::map<std::tuple<std::string, size_t, int>, size_t>
        paramLiveMax;
    // A bound dispatch whose result is claimed through
    // inside the body: `depth` calls of the dispatch
    // result claim, at most `liveMax` of them live.
    struct DispatchEffect {
        FnClaimSummary::DispatchTerm term;
        size_t depth = 1;
        size_t liveMax = 1;
    };
    std::vector<DispatchEffect> dispatches;
    bool hasEffects() const {
        return !rootLiveMax.empty() || !paramLiveMax.empty() ||
            !dispatches.empty();
    }
    bool operator==(const ClaimEffectSummary& other) const;
    bool operator!=(const ClaimEffectSummary& other) const {
        return !(*this == other);
    }
};

// The one claim-summary algebra, shared by the local
// ownership fixpoint and the workspace export walk so
// a summary means the same thing on both sides of a
// module boundary. All operations are deterministic:
// maps/sets order the roots and dependencies, and
// dispatch terms deduplicate by their canonical key.
inline constexpr size_t kMaxClaimDepth = 16;
FnClaimSummary unknownClaimSummary();
void unionClaimSummary(FnClaimSummary& target,
                       const FnClaimSummary& source);
FnClaimSummary prefixedClaimSummary(const FnClaimSummary& source,
                                    const std::string& prefix);
FnClaimSummary claimSummaryAtPath(const FnClaimSummary& source,
                                  const std::string& path);
FnClaimSummary shiftedDownClaimSummary(const FnClaimSummary& source);
FnClaimSummary shiftedUpClaimSummary(const FnClaimSummary& source);
// Apply a callee summary to the actual input summaries:
// concrete roots travel, a parameter dependency selects
// the corresponding input's claims at the shifted depth
// (every subpath of the input flows under the result
// path, so a field claim survives an identity/parameter
// forwarder), dispatch terms keep their inputs
// substituted, and an unknown input poisons only when
// a dependency actually selects it. `typeBindings`
// substitutes the callee's type parameters in dispatch
// receiver/contract-argument patterns.
FnClaimSummary applyClaimSummary(
    const FnClaimSummary& callee,
    const std::vector<FnClaimSummary>& inputs,
    const std::unordered_map<std::string, ResolvedType>*
        typeBindings = nullptr);
// Substitute type parameters in a summary's dispatch
// patterns (the claims themselves name roots, not
// types, so they never change).
FnClaimSummary substituteClaimSummaryTypes(
    FnClaimSummary summary,
    const std::unordered_map<std::string, ResolvedType>& bindings);

struct FunctionSignature {
    std::optional<ResolvedType> receiverType;
    std::vector<ResolvedType> paramTypes;
    ResolvedType returnType;
    // Generic declaration data (PRD section 22 points 1-2): the type
    // parameters of a generic `fn`, or of the generic `implements`
    // block a method belongs to, with their contract bounds. The
    // body is checked against the bounds at the definition; each
    // call site instantiates (monomorphization) and must prove the
    // bounds for its concrete types.
    std::vector<std::string> typeParams;
    std::vector<BoundInfo> bounds;
    bool isGeneric() const { return !typeParams.empty(); }
    // Contract this method implements, when it was declared in an
    // `implements Type with Contract` block; empty otherwise. The
    // identity distinguishes same-spelled contracts from different
    // modules when the method crosses a module boundary.
    std::string contractName;
    std::string contractIdentity;
    // Legacy single-source spelling of the return may-set
    // below: the one source index, SIZE_MAX for a static
    // return, or unset when the may-set names several
    // parameters (or no summary exists yet). Kept in sync by
    // setViewReturnSources for consumers that only need the
    // single-source case; new code reads the may-set.
    std::optional<size_t> viewReturnSourceParam;
    // Proven return may-set: every parameter index (counting
    // `self` as 0 for a method) the returned carrier may
    // borrow from, sorted and unique. A multi-source return
    // (`return if flag { Some(a.span()) } else
    // { Some(b.span()) }`, several explicit returns, a
    // receiver/argument method merge) names all of them, so
    // a caller binds exactly those owners -- mutating a
    // non-source input stays legal, mutating any source
    // while the carrier is live conflicts. Empty with
    // `viewReturnSourceProven` is a proven static return
    // borrowing no owner.
    std::vector<size_t> viewReturnSourceParams;
    // True when the may-set was proven from the defining
    // body (local semantic analysis fixpoint, or the export
    // summary's body provenance walk), not merely derived
    // conservatively from the signature. Only a proven set
    // lets a caller bind exactly those owners; a
    // conservative set (every borrow-typed input, the
    // contract/import fallback) keeps every candidate owner
    // borrowed, which is the same guard set spelled out.
    bool viewReturnSourceProven = false;
    // Symbolic return equation of the defining body, when
    // body analysis (local fixpoint) or the export walk
    // derived one. The collapsed may-set above is its
    // evaluation at the declaration's own type parameters
    // (contract dispatch unresolved, hence conservative);
    // a call site with concrete type arguments re-evaluates
    // it per instantiation and binds exactly the subset
    // the resolved implementations return.
    std::optional<ViewSourceExpr> viewReturnSourceExpr;
    // Evaluated static Pool claims of the return equation
    // (see ViewSourceExpr::staticClaims): the roots a caller
    // must guard exclusively while the returned view lives.
    // Set wherever the may-set is proven or specialized, so
    // a contract-bound dispatch stamps the resolved
    // implementation's claims on the per-call copy.
    std::set<std::string> viewReturnStaticClaims;
    // Field/index paths each may-set source is confined to
    // (see ViewSourcePaths), from the same evaluation that
    // proved the may-set. Set wherever the may-set is
    // proven or specialized; a source with no entry borrows
    // its whole root.
    ViewSourcePaths viewReturnSourcePaths;
    // Equations of sibling declarations this signature's
    // equation references by identity, for the ones an
    // importer cannot resolve by name (private siblings of
    // an exported declaration, and equations an imported
    // callee itself carried). Keyed by callee identity.
    std::unordered_map<std::string, ViewReturnEquationInfo>
        viewReturnCalleeEquations;
    // Implicit fn provenance store effects (ratified design decision,
    // 2026-12-26: provenance is implicit from the source
    // parameter, tracked by the compiler, with no surface
    // syntax): for each parameter index (self is 0) whose
    // place this function may store a closure/carrier
    // value into, the parameter may-set that stored value
    // may borrow from, plus the static Pool roots it may
    // claim. A caller binds exactly those owners while the
    // target place lives. `storeEffectsProven` is false
    // when the set is the conservative fallback (contract
    // dispatch, an unproven import): every borrow-typed
    // input is then named, which is the same guard set.
    struct StoreEffect {
        std::set<size_t> sources;
        std::set<std::string> staticClaims;
    };
    std::map<size_t, StoreEffect> storeEffects;
    bool storeEffectsProven = false;
    // Nested static-claim summary of the returned value
    // (see FnClaimSummary), derived from the defining
    // body by the workspace export walk for an exported
    // declaration whose return may hold a closure, so an
    // imported maker stamps its claim root on the
    // returned closure exactly as a local maker does.
    // Absent when the return cannot hold a closure or
    // no body summary exists (a contract method, a
    // foreign signature); present-but-unknown when the
    // body walk could not prove the provenance, which
    // the importer treats as unknown, never a guess.
    std::optional<FnClaimSummary> nestedClaimSummary;
    // Claim effects of calling this declaration (see
    // ClaimEffectSummary), from the same export walk:
    // a callee claiming through a parameter closure
    // twice live, or once while the caller holds a
    // claim live, conflicts at the importer's `check`.
    std::optional<ClaimEffectSummary> claimEffects;
    // Transient per-call copy only: bounds of the enclosing
    // definition where this call was recorded, for the same
    // nested-bound proof as GenericInstantiationInfo.
    // Declaration signatures leave it empty.
    std::vector<BoundInfo> enclosingBounds;
    // The may-set as a set, from the vector when proven and
    // from the legacy single source otherwise (empty for a
    // static return or when no summary exists; distinguish
    // with hasViewReturnSourceSummary).
    std::set<size_t> viewReturnSources() const;
    bool hasViewReturnSourceSummary() const;
    bool viewReturnIsStatic() const;
    bool viewReturnSourceIncludes(size_t paramIndex) const;
    void setViewReturnSources(std::set<size_t> sources, bool proven);
    std::vector<std::string> scopeParams;
    std::optional<size_t> scopeReturnSourceParam;
    bool isExternal = false;
    bool isBuiltin = false;
    // `@deprecated` on the defining fn/method: call sites warn.
    bool isDeprecated = false;
    std::optional<ExternalCallableInfo> externalInfo;
    // Module-qualified linkage symbol ("src.math::add") of the defining
    // declaration, carried from semantic analysis to the backends so
    // same-named functions in different modules stay distinct call
    // targets. Empty for builtins and foreign/external contracts, which
    // resolve through their own metadata instead.
    std::string identity;
};

struct ContractInfo {
    std::string name;
    // Defining-module identity (`src.lib::Greeter`); builtin
    // contracts use `builtin::Show` and friends. Import aliases
    // keep this identity, so bounds and implementations match the
    // contract itself rather than one spelling of it.
    std::string identity;
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, FunctionSignature> methods;
    std::vector<std::string> methodOrder;
    // Builtin stdlib contracts (`Show`, `Default`, `Send`, `Sync`;
    // PRD section 22 point 3) are foreign to every user package for
    // the orphan rule and cannot be redeclared. `Send`/`Sync` are
    // auto-derived from a type's contents and are never implemented
    // by hand.
    bool isBuiltin = false;
    bool isAutoDerived = false;
};

// One registered contract implementation, manual or `@derive`d:
// `implements Box[T] with Show with T: Show` (PRD section 22 points
// 2-3). Target arguments are patterns: a generic parameter matches
// any type (subject to `bounds`), a concrete type matches only
// itself, so overlap between two implementations is decidable at
// the definition and specialization never exists.
struct ContractImplInfo {
    // Defining-module identity of this implementation, used to
    // register an exported implementation once even when it is
    // reachable through both its shape and its contract.
    std::string identity;
    std::string targetName;
    std::string targetIdentity;
    std::vector<ResolvedType> targetArgs;
    std::vector<std::string> typeParams;
    std::string contractName;
    std::string contractIdentity;
    std::vector<ResolvedType> contractArgs;
    std::vector<BoundInfo> bounds;
    bool isDerived = false;
    SourceSpan span;
};

// One manual contract implementation exported across a module
// boundary, with the method signatures an importer calls. The
// implementation travels with its shared shape/choice, with its
// shared contract, or with both; registration deduplicates by
// ContractImplInfo::identity and overlap-checks distinct ones.
struct ExportedContractImpl {
    ContractImplInfo impl;
    std::unordered_map<std::string, FunctionSignature> methods;
};

// One monomorphization of a generic function at a call site
// (PRD section 22 point 1): the concrete type arguments the call
// was checked with, inferred or written explicitly.
struct GenericInstantiationInfo {
    std::string callee;
    std::vector<ResolvedType> typeArgs;
    // Bounds of the enclosing definition at the call site,
    // so per-instantiation return evaluation can prove a
    // nested generic implementation's bounds (`Box[U]`
    // inside a definition generic over `U: Viewer`).
    std::vector<BoundInfo> enclosingBounds;
};

struct LayoutFieldInfo {
    std::string name;
    ResolvedType type;
    size_t offsetBytes = 0;
    size_t sizeBytes = 0;
    size_t alignBytes = 1;
};

struct LayoutVariantInfo {
    std::string name;
    std::vector<LayoutFieldInfo> payloadFields;
    size_t payloadOffsetBytes = 0;
    size_t payloadSizeBytes = 0;
    size_t payloadAlignBytes = 1;
};

struct TypeLayoutInfo {
    std::string typeName;
    std::string repr = "claw-internal";
    std::string abi = "claw";
    TypeLayoutKind kind = TypeLayoutKind::Unknown;
    AbiPassKind passKind = AbiPassKind::Unknown;
    bool ffiStable = false;
    bool isTemplate = false;
    size_t sizeBytes = 0;
    size_t alignBytes = 1;
    size_t tagSizeBytes = 0;
    size_t payloadOffsetBytes = 0;
    size_t payloadSizeBytes = 0;
    std::vector<LayoutFieldInfo> fields;
    std::vector<LayoutVariantInfo> variants;
};



// A contract bound a call site still has to prove: the generic
// parameter `param` was instantiated with `actual`, which must
// implement `contract` (PRD section 22 points 1-2).
struct BoundCheck {
    std::string param;
    std::string contract;
    std::string contractIdentity;
    std::vector<ResolvedType> contractArgs;
    ResolvedType actual;
};

struct MethodSignature {
    std::string name;
    ResolvedType receiverType;
    FunctionSignature function;
    std::optional<size_t> viewReturnSourceArg;
    bool viewReturnFromReceiver = false;
    bool isBuiltin = false;
    // Contract provenance (PRD section 22 points 2-3): the contract
    // this method came from (empty for an inherent method), whether
    // it was `@derive`d or provided by a builtin contract
    // implementation, and whether its `implements` block is generic
    // (so the call is a monomorphization, not a plain method call).
    std::string contractName;
    std::string contractIdentity;
    bool isDerived = false;
    bool isGenericImpl = false;
    std::vector<BoundCheck> boundChecks;
    // Registered in the builtin table but not part of the ratified
    // surface: sema rejects the call with a tutor diagnostic instead of
    // letting it pass check and fail later in a backend.
    bool isUnratifiedBuiltin = false;
};

struct TargetSpec {
    std::string name = "native64";
    unsigned pointerWidthBits = 64;
    unsigned ptrdiffWidthBits = 64;
};

std::optional<size_t> fixedArrayByteSize(
    size_t elementCount,
    size_t elementSizeBytes,
    const TargetSpec& target);

struct ImportedBinding {
    std::string name;
    SymbolKind kind = SymbolKind::Module;
    // Span of the import that brought this name in, so alias-case
    // and duplicate-import diagnostics point at the import line
    // instead of only naming the file.
    SourceSpan span;
    std::optional<FunctionSignature> functionSignature;
    std::optional<ShapeInfo> shapeInfo;
    // Methods exported with a shared shape: the `share fn` methods
    // of its inherent implements blocks in the defining module
    // (including a generated `@constructor` `new`). Manual
    // contract implementations travel separately below, and only
    // when the contract itself is shared (or builtin): a private
    // contract must not leak through a shared shape.
    std::unordered_map<std::string, FunctionSignature> exportedMethods;
    std::optional<ChoiceInfo> choiceInfo;
    std::optional<ContractInfo> contractInfo;
    std::vector<ExportedContractImpl> exportedContractImpls;
    std::shared_ptr<ModuleInfo> moduleInfo;
    std::string nominalIdentity;
};

struct ModuleInfo {
    std::string moduleName;
    std::unordered_map<std::string, ImportedBinding> exportedItems;
};

struct ChoiceConstructorInfo {
    ResolvedType resultType;
    std::string variantName;
    std::vector<ResolvedType> payloadTypes;
};

struct AnalysisResult {
    std::unordered_map<const Expr*, ResolvedType> exprTypes;
    std::unordered_map<const BindingStmt*, ResolvedType> bindingTypes;
    std::unordered_map<const TryStmt*, ResolvedType> tryBindingTypes;
    std::unordered_map<const ScanStmt*, ResolvedType> scanItemTypes;
    std::unordered_map<const ScanStmt*, ResolvedType> scanIndexTypes;
    std::unordered_map<const Expr*, ChoiceConstructorInfo> choiceConstructors;
    std::unordered_map<const FnDecl*, FunctionSignature> functionSignatures;
    std::unordered_map<std::string, FunctionSignature> functionsByName;
    std::unordered_map<std::string, ShapeInfo> shapesByName;
    std::unordered_map<std::string, ChoiceInfo> choicesByName;
    // Nominal identity ("src.left::Point") -> declaration info. A type
    // carrying an identity resolves only through these maps: falling
    // back to the bare name would silently pick a same-named shape or
    // choice imported from another module.
    std::unordered_map<std::string, ShapeInfo> shapesByIdentity;
    std::unordered_map<std::string, ChoiceInfo> choicesByIdentity;
    std::unordered_map<std::string, ContractInfo> contractsByName;
    std::unordered_map<std::string, FunctionSignature> contractMethods;
    std::unordered_map<std::string, std::vector<std::string>> shapeContracts;
    // Every contract implementation in the module, manual and
    // `@derive`d, in registration order (PRD section 22 points 2-3).
    // The orphan rule and the overlap check run over this list.
    std::vector<ContractImplInfo> contractImpls;
    // Types and contracts declared in this module. The orphan rule
    // (point 2) allows an implementation only when the contract or
    // the type is local; builtin and imported names are foreign.
    std::unordered_set<std::string> localTypeNames;
    std::unordered_set<std::string> localContractNames;
    // Shapes declared `share shape` in this module: only their
    // inherent `share fn` methods export (PRD section 1). A
    // `share fn` anywhere else would silently export nothing, so
    // sema rejects it by name instead.
    std::unordered_set<std::string> localSharedShapeNames;
    // Resolved method signature per call callee expression, recorded
    // while the generic context that produced it is still active, so
    // MIR lowering and ownership see the same resolution afterwards.
    std::unordered_map<const Expr*, MethodSignature> callMethodSignatures;
    std::unordered_map<const CallExpr*, GenericInstantiationInfo> callInstantiations;
    // Per-call-site signature whose return may-set was
    // re-evaluated at that call's instantiation (a generic
    // callee, or a generic-impl method receiver): the same
    // signature with the exact subset the resolved
    // implementations return, proven. Ownership and MIR
    // read it through lookupCallableSignature, so a
    // non-source owner stays mutable while the carrier is
    // live and every source stays guarded. Keyed by the
    // callee expression, like callMethodSignatures.
    std::unordered_map<const Expr*, FunctionSignature>
        callFunctionSignatures;
    // Operator method signature per binary/unary expression,
    // recorded while the generic bounds that resolved it are
    // active (a bound operator on a type parameter has no
    // `Type.method` registry entry afterwards), then
    // specialized per instantiation like a method call.
    std::unordered_map<const Expr*, FunctionSignature>
        callOperatorSignatures;
};

class TypeCatalog {
public:
    TypeCatalog();

    void registerShapeName(const std::string& name, std::optional<size_t> arity = std::nullopt);
    void registerViewShapeName(const std::string& name, const std::string& scopeParamName);
    void registerChoiceName(const std::string& name, std::optional<size_t> arity = std::nullopt);
    void registerNominalIdentity(const std::string& name, const std::string& identity);
    std::string nominalIdentityFor(const std::string& name) const;
    bool hasNamedType(const std::string& name) const;
    // True for the closed set of built-in type names (String, Int32,
    // Bool, Result, Maybe, Vec, Span, Arena, ...). User declarations
    // may not reuse these names.
    bool isBuiltinTypeName(const std::string& name) const;
    ResolvedType resolveType(
        const TypeNode* node,
        const std::unordered_set<std::string>& localTypeParams,
        std::vector<Diagnostic>* diagnostics,
        const TargetSpec& target = TargetSpec{}) const;

private:
    std::unordered_set<std::string> builtinPlainTypes;
    std::unordered_set<std::string> builtinOwnedTypes;
    std::unordered_set<std::string> builtinViewTypes;
    std::unordered_set<std::string> shapeNames;
    std::unordered_set<std::string> choiceNames;
    std::unordered_map<std::string, std::string> viewShapeScopeParams;
    std::unordered_map<std::string, size_t> knownTypeArities;
    std::unordered_map<std::string, std::string> nominalIdentities;

    void registerKnownTypeArity(const std::string& name, size_t arity);
    std::optional<size_t> lookupKnownTypeArity(const std::string& name) const;
};

ResolvedType makeUnknownType(const std::string& name = "");
std::string canonicalTypeName(std::string_view name);
std::string nominalTypeIdentity(std::string_view moduleName, std::string_view typeName);
// True for the builtin Result[T, E] / Maybe[T] template spelling
// (synthetic per-module copy or the user's explicit redeclaration of
// the builtin). Those are one global type with no nominal identity;
// a same-named choice with any other shape is a distinct nominal type.
bool isBuiltinChoiceTemplateDecl(const ChoiceDecl& choice);
ResolvedType makeOpaqueExternalType(const std::string& name = "");
ResolvedType adaptMemberType(const ResolvedType& baseType, const ResolvedType& fieldType);
std::unordered_map<std::string, ResolvedType> buildTypeBindings(
    const std::vector<std::string>& paramNames,
    const std::vector<ResolvedType>& argTypes);
ResolvedType substituteType(
    const ResolvedType& type,
    const std::unordered_map<std::string, ResolvedType>& bindings);
void collectNamedScopeNames(const ResolvedType& type, std::vector<std::string>& names);
void populateFunctionScopeMetadata(FunctionSignature& signature);
// True for a type that carries a borrow of some owner: a view
// (`ref T`, `Str`), a `Span`, or the Maybe/Result wrappers the
// borrow checker treats as carriers.
bool typeCarriesBorrow(const ResolvedType& type);
// True when a type carries a borrow or may carry one at some
// generic instantiation: a type parameter `T` (or an aggregate
// mentioning one) instantiated with `Str`/`Span`/`ref U` is a
// carrier even though its spelling names no view. Provenance
// equations are recorded under this wider gate so a generic
// identity `fn first[T](left: T, right: T) -> T { return left }`
// proves source {0} exactly instead of leaving every carrier
// argument guarded at the call site; the definite-carrier
// obligations (CAT0114 for an unproven return) stay under
// typeCarriesBorrow, because `T` may equally be owned.
bool typeMayCarryBorrow(const ResolvedType& type);
// True when the type spelling itself contains an `fn`
// value (a closure, or a container/payload/field spelling
// holding one). Nominal shape/choice fields are not
// visible in the spelling; semantic analysis expands
// those through its registries.
bool typeContainsFnValue(const ResolvedType& type);
// True when a value of this type may carry implicit
// provenance: a borrow carrier, a generic that may
// instantiate as one, or a value containing `fn` whose
// captures may borrow a parameter source.
bool typeMayCarryProvenance(const ResolvedType& type);
// Conservative signature-only derivation of the return
// may-set for a callable whose body is not available here
// (contract methods, export summaries before body
// provenance, a local signature before its body is
// analyzed): every borrow-typed input (a borrowed receiver
// counting `self` as 0, each view/carrier/Fn parameter) is
// a candidate source, and the empty set when no input can
// be borrowed from. A safe body may only return a borrow
// of a borrow-typed input or a static, so this set is a
// complete guard set; it is never marked proven, so call
// sites keep every candidate owner borrowed exactly as
// the set names. Body analysis replaces it with the exact
// proven subset.
void deriveConservativeViewReturnSource(FunctionSignature& signature);
bool sameType(const ResolvedType& left, const ResolvedType& right);
bool isNumericTypeName(const std::string& name);
bool isIntegerLikeTypeName(const std::string& name);
bool isIntegerLiteralType(const ResolvedType& type);
bool isSupportedRangeElementType(const ResolvedType& type);
// Plain scalar element admitted in Vec[T]/Span[T]: Bool, Char, every
// integer width, USize, Float32 and Float64. Float128 stays staged
// with its lowering; owned/borrowed/generic elements need drop glue.
// Array[T, N] boundary: Int32, UInt8 and Id[T].
bool isSupportedCollectionElementType(const ResolvedType& type);
bool isPlainScalarElementType(const ResolvedType& type);
// Vec[T]/Span[T] boundary: plain scalars plus the plain arena
// handle Id[T] (no per-element drop glue for either).
bool isSupportedSequenceElementType(const ResolvedType& type);
bool isSupportedRangeType(const ResolvedType& type);
// Auto-deref (ratified design decision, 2026-12-22): Cat has no `*` deref operator;
// `ref`/`ref mut` dereference automatically, one way only. A borrow
// of a plain scalar (Bool, Char, integer/float widths, USize) used
// where its value is expected reads through the borrow and copies
// the scalar. Owned aggregates never copy out through a borrow:
// that would move out of borrowed storage. Returns the peeled
// plain type for such borrows, the type unchanged otherwise.
ResolvedType autoDerefScalarType(const ResolvedType& type);
bool canAssignType(const ResolvedType& from, const ResolvedType& to);
bool canCompareTypes(const ResolvedType& left, const ResolvedType& right);
TargetSpec defaultTargetSpec();
std::optional<TypeLayoutInfo> computeTypeLayout(
    const ResolvedType& type,
    const AnalysisResult& analysis,
    const TargetSpec& target);
// Inline stride of one Array[T, N] element slot: the real layout
// size of T rounded up to its alignment, computed with checked
// arithmetic and without the 16 MiB materialization cap that
// computeTypeLayout applies, so a huge-but-legal element (for
// example Array[Int64, 2305843009213693951] nested inside another
// Array) still yields its exact stride. Nullopt when T has no
// concrete layout here (generic parameter, unknown or cyclic
// type, a shape/choice missing from `analysis`, or a layout whose
// own size already overflows the target size limit).
std::optional<size_t> fixedArrayElementStrideBytes(
    const ResolvedType& elementType,
    const AnalysisResult& analysis,
    const TargetSpec& target);
// Shared tutor diagnostic for an Array[T, N] whose N element slots
// overflow the target size limit, used by both the type catalog
// (builtin/nested elements) and semantic validation (shape,
// choice and Maybe/Result elements).
std::string fixedArrayOverflowDiagnostic(
    const ResolvedType& arrayType,
    size_t length,
    size_t elementStrideBytes);
std::string describeTypeLayoutKind(TypeLayoutKind kind);
std::string describeAbiPassKind(AbiPassKind kind);
std::string describeLinkageKind(LinkageKind kind);

} // namespace claw::frontend
