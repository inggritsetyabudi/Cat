#pragma once

#include "claw_frontend/compat/compat.h"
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

// The contract-only writable-Span return spelling
// (ratified design decision, 2026-12-27, option A): a
// contract method -- and only a contract method, with
// its implementation spelling the same form -- may
// declare `-> ref mut Span[T]`. The spelling is a
// proof obligation, not a borrow of a Span slot: the
// value that crosses the boundary is the plain
// `Span[T]` (address + length), proven writable
// because every implementation return path must
// derive it from a unique `ref mut` source. Outside
// a contract the form keeps the old rule (a safe
// function cannot return a `ref mut` view, CAT0114),
// so signatures normalize the spelling to the plain
// Span and carry the obligation in
// FunctionSignature::contractRefMutSpanReturn.
inline bool isRefMutSpanType(const ResolvedType& type) {
    return type.name == "Span" && !type.isGeneric &&
        type.viewKind == "ref mut" && type.viewScope.empty() &&
        type.scopeName.empty() && type.params.size() == 1;
}

inline ResolvedType plainSpanType(ResolvedType type) {
    type.viewKind.clear();
    type.category = TypeCategory::Owned;
    return type;
}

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
    // Registered identity-only because an imported
    // binding's types name this shape transitively,
    // without the importer importing the type by
    // name: fields are known to ownership (a closure
    // inside is seen), but field access in the
    // importer still reports the declaration as not
    // imported, exactly as before.
    bool isTransitiveOnly = false;
    // Contracts derived with `@derive(Show, Default)` (PRD section
    // 22 point 3), in annotation order.
    std::vector<std::string> derivedContracts;
    // `@since`/`@deprecated` dating metadata of the declaration
    // (compatibility decision 2027-01-01): naming the type in a
    // type position or constructing it gates on these facts.
    compat::CompatMetadata compat;
};

struct ChoiceVariantInfo {
    std::vector<ResolvedType> payloadTypes;
};

struct ChoiceInfo {
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, ChoiceVariantInfo> variants;
    std::vector<std::string> variantOrder;
    std::vector<std::string> derivedContracts;
    // Identity-only transitive registration, as
    // ShapeInfo::isTransitiveOnly: payloads are known
    // to ownership, variants stay not visible in the
    // importer until the choice is imported by name.
    bool isTransitiveOnly = false;
    // `@since`/`@deprecated` dating metadata, as ShapeInfo.
    compat::CompatMetadata compat;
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
    // Self-referential provenance (integrasi42 audit2): a
    // value whose stored closure/carrier may borrow a
    // place inside the value itself (`Holder` whose `fs`
    // closure captured a Span of its own `xs`). Paths are
    // inside this value; the receiving binding/place
    // guards exactly those paths while it lives, so a
    // sibling mutation before the stored closure's last
    // call conflicts exactly as a direct install does.
    std::set<std::vector<std::string>> selfPaths;
    // Provenance from a local owner of the defining body,
    // keyed by that binding's identity key (backend
    // binding key in sema, env name in the export walk):
    // a closure capturing a Span of a local `h.xs` borrows
    // `h` at path `xs`, which no parameter index names.
    // Storing/returning such a value is exact only into
    // that same local (where it becomes `selfPaths`) or
    // while that local outlives the carrier; crossing a
    // frame boundary any other way is an escape, never a
    // proven empty may-set.
    std::map<std::string, std::set<std::vector<std::string>>>
        localPaths;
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
    std::set<std::vector<std::string>> selfPaths;
    std::map<std::string, std::set<std::vector<std::string>>>
        localPaths;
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
    // A dependency's recorded invocation arguments,
    // shared copy-on-write: dependencies are copied
    // into a set per claim depth (a wildcard
    // dependency materializes at every depth up to
    // the saturation cap), per fixpoint pass, and per
    // union, and a plain vector deep-copied every
    // argument summary -- maps, sets, and nested
    // dependencies included -- on each copy. The
    // arguments are only ever replaced whole or
    // appended to before the dependency is published,
    // so sharing with detach-on-append is exact.
    class SharedClaimArgs {
        std::shared_ptr<const std::vector<FnClaimSummary>>
            args_;

    public:
        SharedClaimArgs() = default;
        SharedClaimArgs(
            const std::vector<FnClaimSummary>& args)
            : args_(args.empty()
                        ? nullptr
                        : std::make_shared<
                              const std::vector<
                                  FnClaimSummary>>(args)) {}
        SharedClaimArgs(std::vector<FnClaimSummary>&& args)
            : args_(args.empty()
                        ? nullptr
                        : std::make_shared<
                              const std::vector<
                                  FnClaimSummary>>(
                              std::move(args))) {}
        SharedClaimArgs& operator=(
            const std::vector<FnClaimSummary>& args) {
            *this = SharedClaimArgs(args);
            return *this;
        }
        SharedClaimArgs& operator=(
            std::vector<FnClaimSummary>&& args) {
            *this = SharedClaimArgs(std::move(args));
            return *this;
        }
        bool empty() const { return !args_ || args_->empty(); }
        size_t size() const { return args_ ? args_->size() : 0; }
        const FnClaimSummary& operator[](size_t index) const {
            return (*args_)[index];
        }
        auto begin() const {
            static const std::vector<FnClaimSummary> none;
            return args_ ? args_->begin() : none.begin();
        }
        auto end() const {
            static const std::vector<FnClaimSummary> none;
            return args_ ? args_->end() : none.end();
        }
        void push_back(const FnClaimSummary& arg) {
            std::vector<FnClaimSummary> next =
                args_ ? *args_
                      : std::vector<FnClaimSummary>{};
            next.push_back(arg);
            *this = SharedClaimArgs(std::move(next));
        }
        // The plain vector, for the places that store
        // the arguments in their own container.
        const std::vector<FnClaimSummary>& vec() const {
            static const std::vector<FnClaimSummary> none;
            return args_ ? *args_ : none;
        }
        operator const std::vector<FnClaimSummary>&() const {
            return vec();
        }
    };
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
        // When >= 0, this term names what the dispatch
        // may have stored into that input place (the
        // receiver counting as input 0), not the
        // returned value: the implementation's store
        // summary for that place, read at `resultPath`
        // inside it. An implementation that creates a
        // claimer itself and stores it into its
        // receiver (`arm` pushing `|| claim()`) names
        // no argument summary, so unioning argument
        // summaries into the receiver lost the claim
        // entirely (integrasi43 audit).
        int storeTarget = -1;
        std::string contractName;
        std::string contractIdentity;
        std::string methodName;
        ResolvedType receiverType;
        std::vector<ResolvedType> contractArgs;
        // One input summary per callee input, receiver
        // first when the method has `self`.
        std::vector<FnClaimSummary> inputs;
        // When set, this term names the claim event of
        // calling the dispatch result (its subvalue at
        // `resultPath`) once with these argument
        // summaries, not the returned value's summary:
        // a bound dispatch returning a dispatch closure
        // (`get_dispatch(ref m)` returning
        // `|f| apply(f)`) called with a claiming
        // closure claims through that argument, and
        // recording only the dispatch term lost the
        // invocation argument entirely.
        std::optional<std::vector<FnClaimSummary>>
            callArgs;
        // Structural equality, the same equivalence
        // summary dispatch deduplication uses.
        bool operator==(const DispatchTerm& other) const;
        bool operator!=(const DispatchTerm& other) const {
            return !(*this == other);
        }
    };
    // One symbolic claim dependency: the value claims
    // what the subvalue at `path` of input `input`
    // claims at the shifted depth. `args` records the
    // summaries the input closure was invoked with
    // when the dependency was recorded (`f(claimer)`
    // inside a body): composing the dependency with
    // an actual input that itself claims through its
    // arguments (`apply`) needs those invocation
    // arguments, or the claim is lost. A non-empty
    // `placeholderId` marks the identity dependency
    // seeded for a parameter whose actual summary is
    // not known yet; it names that parameter so the
    // dependency can cross a closure boundary and
    // still be composed in the namespace that owns
    // the parameter, instead of aliasing an index in
    // the wrong namespace.
    struct ClaimDep {
        std::string path;
        size_t input = 0;
        int delta = 0;
        SharedClaimArgs args;
        std::string placeholderId;
        // True only for the seed identity dependency
        // itself, before any invocation is recorded on
        // it: composing it records the invocation
        // arguments instead of resolving the index,
        // because the actual closure is not known in
        // that namespace yet. Once recorded, the
        // dependency is concrete in the owning
        // namespace and composes by index.
        bool identityPlaceholder = false;
        bool operator<(const ClaimDep& other) const;
        bool operator==(const ClaimDep& other) const {
            return !(*this < other) && !(other < *this);
        }
    };
    bool unknown = false;
    std::map<std::string,
             std::map<size_t, std::set<std::string>>>
        claims;
    // The result subvalue at the map key path claims
    // what that enclosing-declaration input subvalue
    // claims at the shifted depth.
    std::map<std::string,
             std::map<size_t, std::set<ClaimDep>>>
        paramDeps;
    // Same dependency shape, different namespace: the
    // subvalue at the map key path, when called at
    // the key depth, claims what the call argument
    // at the dependency index claims at depth
    // 1 + delta. This is how a closure that calls
    // one of its own parameters (`|f| f()`) stays
    // symbolic instead of unknown: the claim is
    // composed at the call site from the actual
    // argument, never guessed at the definition.
    // `paramDeps` names the enclosing declaration's
    // inputs; `callDeps` names this value's own call
    // arguments, so the two never alias each other's
    // index space.
    std::map<std::string,
             std::map<size_t, std::set<ClaimDep>>>
        callDeps;
    std::vector<DispatchTerm> dispatches;
    // Closure literals this summary's value may be,
    // spelled as the pointer segment of their
    // `closure-param:` placeholder ids. A call
    // dependency whose placeholder names one of these
    // literals is bound by calling this value; one
    // naming a nested literal (`|| |f| apply(f)`) is
    // bound by the later call of the returned value.
    // Without the origin the two are indistinguishable
    // at the call site: composing the nested
    // dependency here lost its claim, and not
    // composing the own dependency lost an extractor
    // claim (`|x| x`, `|x| x.f`).
    std::set<std::string> closureOrigins;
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
        if (!dispatches.empty()) {
            return true;
        }
        for (const auto& [path, byDepth] : callDeps) {
            (void)path;
            for (const auto& [depth, deps] : byDepth) {
                (void)depth;
                if (!deps.empty()) {
                    return true;
                }
            }
        }
        return false;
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
//
// A per-key maximum cannot name two different keys
// live at once: `evil(f, p)` claiming once through
// the plain `fn` parameter `f` while the handle
// parameter `p` is still live has (f, 1) -> 1 and no
// root at all, yet handing it a closure claiming
// `pool` beside a `pool.take()` handle is two live
// claims of one root. `livePairs` therefore records
// every pair of distinct claim keys the body may
// hold simultaneously -- a claim event beside a held
// input claim (depth delta 0: the input value itself
// is the handle, or carries it), a claim event beside
// another live claim, two claim events in one value.
// The importer resolves both keys against the actual
// arguments and rejects when they name one root; a
// sequential body (the handle's last use before the
// claim) records no pair and stays legal to compile,
// panicking by the take-once contract exactly as a
// sequential second claim in one body does.
struct ClaimEffectSummary {
    bool unknown = false;
    std::map<std::string, size_t> rootLiveMax;
    // Keyed by (place path in the input, input index,
    // depth delta): a claim through `holder.f()` where
    // `holder` is input 0 is (".f", 0, 1). Depth delta
    // 0 is the held claim of the input value itself.
    std::map<std::tuple<std::string, size_t, int>, size_t>
        paramLiveMax;
    // Invocation argument summaries recorded on a
    // parameter dependency, per dependency key: an
    // imported `call_with(g, f)` invokes input 0 with
    // input 1, and without the recorded arguments the
    // importer composed the dispatch input's call
    // dependencies with nothing and the claim through
    // the claiming argument vanished. Summaries are in
    // the callee's input namespace; the importer
    // substitutes its actual inputs. One entry per
    // distinct invocation of the dependency.
    std::map<std::tuple<std::string, size_t, int>,
             std::vector<std::vector<FnClaimSummary>>>
        paramArgs;
    // A bound dispatch whose result is claimed through
    // inside the body: `depth` calls of the dispatch
    // result claim, at most `liveMax` of them live.
    struct DispatchEffect {
        FnClaimSummary::DispatchTerm term;
        size_t depth = 1;
        size_t liveMax = 1;
    };
    std::vector<DispatchEffect> dispatches;
    // One claim key, in the same three spellings the
    // maxima above use, for the simultaneity pairs.
    struct Key {
        enum class Kind { Root, Param, Dispatch };
        Kind kind = Kind::Root;
        std::string root;
        std::tuple<std::string, size_t, int> dep{"", 0, 0};
        std::vector<FnClaimSummary> args;
        // True when `args` is a recorded invocation
        // (possibly with no arguments, `f()`), as
        // opposed to no invocation recorded at all.
        bool argsRecorded = false;
        DispatchEffect dispatch;
        bool operator==(const Key& other) const;
        bool operator<(const Key& other) const;
    };
    // Normalized (first < second) pairs of distinct
    // keys simultaneously live in the body.
    std::set<std::pair<Key, Key>> livePairs;
    bool hasEffects() const {
        return !rootLiveMax.empty() || !paramLiveMax.empty() ||
            !dispatches.empty() || !livePairs.empty();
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
// Claim depths saturate at this cap instead of
// dropping: a claim deeper than the cap is recorded
// at the cap, so a full invocation beside a live
// handle still rejects. Saturation is conservative
// only for a partial invocation that stops exactly
// at the cap while the claim sits deeper. The cap
// matches the parser's source-nesting limit (256):
// a claim depth a program can spell is bounded by
// the nested closure literals or the nested `fn`
// return type that carries it, both of which the
// parser already bounds at 256, so every spellable
// partial invocation is exact and saturation only
// absorbs depths a recursive summary composition
// invents past anything the source can name.
inline constexpr size_t kMaxClaimDepth = 256;
FnClaimSummary unknownClaimSummary();
// Unions source into target; returns whether target
// changed, so fixpoint callers need not copy the
// whole summary to compare before and after (a
// saturated summary carries a dependency set per
// claim depth, and the copy plus compare per pass
// per declaration was allocation traffic of its own).
bool unionClaimSummary(FnClaimSummary& target,
                       const FnClaimSummary& source);
FnClaimSummary prefixedClaimSummary(const FnClaimSummary& source,
                                    const std::string& prefix);
FnClaimSummary claimSummaryAtPath(const FnClaimSummary& source,
                                  const std::string& path);
// Element extraction: a known literal index reads that
// literal element (`[]i`) plus whatever an unknown-index
// store may have placed there (`[]`); any other index
// may read every element.
FnClaimSummary claimSummaryAtElement(
    const FnClaimSummary& source,
    const std::optional<size_t>& literalIndex);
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
// Compose call dependencies with the actual argument
// summaries of one call: the depth-1 claim event of
// invoking a value whose summary carries `deps` at
// depth 1 with `inputs`. A placeholder dependency
// (the callee is a parameter whose actual summary is
// not known yet) is recorded with these invocation
// arguments instead of composed, so the namespace
// that owns the parameter composes it later with the
// actual closure -- including an actual that itself
// claims through its arguments.
// Route a closure body's placeholder dependencies to
// the namespace that owns each parameter: this
// closure's own parameters are its call arguments, so
// their dependencies bind to `callDeps` with the
// identity placeholder cleared -- calling this
// concrete closure composes the dependency with the
// actual argument handed over, exactly as calling a
// named helper does. A captured parameter of an
// enclosing closure/declaration rides as a parameter
// dependency (placeholder intact) until that
// namespace composes it with the actual closure.
void routeClosureClaimDeps(
    FnClaimSummary& summary,
    const std::set<std::string>& ownPlaceholderIds);
FnClaimSummary applyClaimCallDeps(
    const std::set<FnClaimSummary::ClaimDep>& deps,
    const std::vector<FnClaimSummary>& inputs,
    size_t baseDepth = 1);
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
    // Self-referential return provenance: paths inside
    // the returned value its stored closure/carrier may
    // borrow (a maker returning a Holder whose `fs`
    // closure captured its own `xs`). The receiving
    // binding guards those paths of itself.
    std::set<std::vector<std::string>> viewReturnSelfPaths;
    // Proven writable plain-`Span` return: every return
    // path of the defining body yields a Span derived
    // from a unique mutable (`ref mut`) source, so a
    // caller may store through the returned Span exactly
    // as through a Span created from its own `ref mut`
    // owner. The plain `Span[T]` return type alone
    // carries no such proof (it may come from a shared
    // borrow, like a plain Span parameter), so this is
    // set only from a body proof: the workspace export
    // walk for an imported declaration. A foreign
    // signature keeps it false; a local declaration is
    // re-proven from its body by the ownership checker
    // instead. The one contract exception is below: a
    // contract method spelled `-> ref mut Span[T]`
    // (and its matching implementation) carries the
    // proof in the signature itself, because the
    // implementation body is checked against that
    // obligation at its definition.
    bool viewReturnProvenWritableSpan = false;
    // Contract-only `-> ref mut Span[T]` return
    // spelling (ratified design decision, 2026-12-27,
    // option A; see isRefMutSpanType). True only on a
    // contract method signature and on an
    // implementation method whose contract spells the
    // form and which spells it back exactly; the
    // stored returnType is the plain `Span[T]` the
    // caller receives, and viewReturnProvenWritableSpan
    // is set with it so dispatch (generic bound, local,
    // imported, `share`) is writable exactly as a
    // body-proven plain Span return is. An
    // implementation that spells the form without the
    // contract spelling it, or a plain contract
    // dispatch, never sets this.
    bool contractRefMutSpanReturn = false;
    // Proven independent tuple return: every return
    // path yields a tuple whose closure elements do not
    // borrow or share a sibling element's environment,
    // so destructuring it needs no sibling guard. Set
    // only from a body proof (the workspace export walk
    // for an imported maker); a contract method and a
    // foreign signature keep it false, and a local
    // declaration is re-proven from its body by the
    // ownership checker instead.
    bool tupleReturnProvenIndependent = false;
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
        // Paths inside each source input the stored value
        // may borrow (ViewSourcePaths convention: no entry
        // borrows the whole input). A self-store (`arm`
        // storing a closure capturing `self.xs` into
        // `self.fs`) names source == target with path
        // `xs`, so the caller guards exactly that sibling
        // of the target place instead of dropping the
        // effect as a same-place no-op.
        ViewSourcePaths sourcePaths;
        // Paths inside the target place itself the stored
        // value may borrow, when the defining body proved
        // the borrow is of the target's own storage rather
        // than of a named input.
        std::set<std::vector<std::string>> selfPaths;
        std::set<std::string> staticClaims;
        // Places inside the target parameter the stored
        // value may land in (`arm` stores into `self.fs`
        // at path `fs[]`), when every store in the
        // defining body named its slot exactly. Nullopt
        // is unknown (a carrier write-through, an
        // unproven import): the caller then guards the
        // whole target root. A known place lets the
        // self-guard release once that place's last use
        // passes, even while a disjoint sibling field of
        // the root is still used (call-then-push after
        // `arm`).
        std::optional<std::set<std::vector<std::string>>>
            placePaths;
    };
    std::map<size_t, StoreEffect> storeEffects;
    bool storeEffectsProven = false;
    // Implicit fn provenance conflict pairs (integration
    // batch 34): a plain `fn` parameter carries provenance
    // from an unknown source owner. Each pair names a
    // source input (self is 0) whose closure/carrier value
    // may be called or may escape after this body changes
    // the owner behind the mutated input, at the mutated
    // field/index path (empty for the whole root). A caller
    // whose source value borrows the same owner the
    // mutated input changes then conflicts CAT0202, while
    // a different owner, a disjoint field, a read-only
    // body, and a change after the last use (no pair)
    // stay legal. Derived by the workspace export walk
    // for an exported declaration; a local callee is
    // rechecked with the alias seeded instead, so no
    // summary is needed in-module. `fnConflictProven`
    // false means no proven summary travels (a contract
    // method, a foreign signature, an unproven walk):
    // the caller then treats every alias between a
    // closure-carrying input and a changeable input as a
    // conflict, never a guess that it is safe.
    struct FnConflictPair {
        size_t source = 0;
        size_t mutated = 0;
        std::vector<std::string> mutatedPath;
        bool operator<(const FnConflictPair& other) const {
            if (source != other.source) return source < other.source;
            if (mutated != other.mutated) {
                return mutated < other.mutated;
            }
            return mutatedPath < other.mutatedPath;
        }
        bool operator==(const FnConflictPair& other) const {
            return source == other.source &&
                mutated == other.mutated &&
                mutatedPath == other.mutatedPath;
        }
    };
    std::set<FnConflictPair> fnConflictPairs;
    // Owner places this body may change, by input index
    // and path inside that input, whether or not a pair
    // above names them: a caller whose closure value is
    // still used after the call conflicts with any such
    // change, even one after the callee's own last use
    // of the closure.
    std::map<size_t, std::set<std::vector<std::string>>>
        fnMutatedPaths;
    bool fnConflictProven = false;
    // Whole-value may-replace summary (integrasi70):
    // every parameter index (self is 0 for a method)
    // whose whole value this body may replace through
    // its `ref mut` carrier -- a direct whole assign,
    // an alias, or forwarding to a callee whose
    // matching parameter may be replaced, to a least
    // fixpoint over the defining module and the proven
    // summaries of the callees it imports (workspace
    // and stdlib alike). Field mutation and whole
    // field replacement never name a parameter, so a
    // sentinel helper that only touches fields proves
    // an empty set. Derived by the workspace export
    // walk for an exported declaration; a local callee
    // is re-proven from its body by the drop pass
    // instead. `mayReplaceProven` false means no body
    // summary travels (a contract method, a foreign
    // signature, an opaque dependency): a caller
    // handing the whole `ref mut self` of a `drop` to
    // such a callee is rejected conservatively
    // (CAT0109), never guessed safe. A proven set is
    // a sound over-approximation: handing the value to
    // an unproven callee inside the body names the
    // parameter here.
    std::set<size_t> mayReplaceParams;
    bool mayReplaceProven = false;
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
    // Nested claim summary this call may store into each
    // input place (key: input index, self is 0), derived
    // from the defining body exactly like the return
    // summary: a helper pushing a maker into a `ref mut`
    // Vec stamps the element claim on the caller's
    // container, so extracting and calling it twice live
    // conflicts at `check`. Absent when unproven (a
    // contract declaration, a foreign signature); the
    // caller then keeps its conservative unknown store.
    std::map<size_t, FnClaimSummary> storeClaimSummaries;
    bool storeClaimSummariesProven = false;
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
    // `@since`/`@deprecated` dating metadata of the defining
    // fn/method (compatibility decision 2027-01-01): call sites
    // warn on a deprecated callee, and error on a callee newer
    // than the project edition or already removed in it.
    compat::CompatMetadata compat;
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
    // `@since`/`@deprecated` dating metadata of the contract
    // declaration: naming it in a bound or implementing it
    // gates on these facts.
    compat::CompatMetadata compat;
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

// One exported member's documentation, carried on the
// owning item's binding in source order so `claw doc`
// renders the member under its owner with the identical
// signature, `///`, and dating metadata written at the
// origin -- including through a library gate re-export.
// Members are inherent `share fn` methods, contract methods,
// contract-implementation methods, `share` shape fields, and
// choice variants. The signature is the AST spelling
// (parameter names, the receiver form, an `implements`
// header with its bound clause, or an owner header above a
// field/variant), which the resolved FunctionSignature alone
// no longer knows.
struct ExportedMethodDocumentation {
    std::string name;
    std::string signature;
    std::optional<std::string> documentation;
    compat::CompatMetadata compat;
    // Heading after `Owner.`: the member name, or
    // `method (Contract)` for a contract implementation, so
    // it never reads as an inherent callable. Empty means
    // the plain name.
    std::string heading;
};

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
    // The exported members' documentation (inherent share
    // methods, contract methods, contract-implementation
    // methods, share fields, variants), in declaration
    // order; the lookup maps above lose both order and the
    // `///`.
    std::vector<ExportedMethodDocumentation> exportedMethodDocs;
    std::optional<ChoiceInfo> choiceInfo;
    std::optional<ContractInfo> contractInfo;
    std::vector<ExportedContractImpl> exportedContractImpls;
    std::shared_ptr<ModuleInfo> moduleInfo;
    std::string nominalIdentity;
    // The origin declaration's `///` documentation, carried
    // across module/package boundaries so `claw doc` on a
    // library gate renders re-exported items with the
    // documentation written where they are defined.
    std::optional<std::string> documentation;
    // The origin declaration's `@since`/`@deprecated` dating
    // metadata, carried the same way for `claw doc`; semantic
    // gating reads the copy inside the signature/info above.
    compat::CompatMetadata compat;
    // Shape/choice declarations this binding's types
    // name transitively (a maker returning a shape the
    // importer never imported by name, a shape field
    // of another shape), keyed by nominal identity.
    // Registered identity-only in the importer: the
    // type stays unnameable there, but its fields are
    // known, so a closure inside it is seen exactly
    // as when the type is imported by name.
    std::unordered_map<std::string, ShapeInfo> transitiveShapes;
    std::unordered_map<std::string, ChoiceInfo> transitiveChoices;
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
    // Types declared `share shape` / `share choice` in this
    // module: only their inherent `share fn` methods export
    // (PRD section 1). A `share fn` anywhere else would
    // silently export nothing, so sema rejects it by name
    // instead.
    std::unordered_set<std::string> localSharedTypeNames;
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
