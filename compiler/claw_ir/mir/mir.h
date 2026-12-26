#pragma once

#include "claw_semantic/type_checking/types.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace claw::frontend {

class SemanticAnalyzer;
struct OwnershipResult;
struct ModuleDecl;
struct Decl;
struct Stmt;
struct Expr;
struct FnDecl;
struct ClosureExpr;
struct ShapeDecl;
struct ChoiceDecl;
struct StaticDecl;
struct BlockStmt;

// Source position of one IR instruction (1-based; line 0 = unknown).
// Stamped at the MIR appendInst funnel from the AST node being
// lowered, copied MIR -> LIR, and printed by direct admission as
// module:line:col so a rejection names the instruction, not the fn.
struct IrSpan {
    size_t line = 0;
    size_t column = 0;
};

struct MirTemporaryDrop {
    std::string name;
    std::string type;
    std::string bindingKey;
};

// Ownership category of the place a value names, stamped at lowering
// from the resolved type (the type string alone cannot tell an owned
// shape from a plain one). This is the marker the MIR move/borrow
// analyses need: without it a consuming use cannot be told apart
// from a borrow at MIR level.
enum class MirPlaceKind {
    Unknown,
    Plain,
    Owned,
    Ref,
    RefMut,
    // Borrow carrier (Span, Maybe[ref Str]): copying it carries an
    // existing borrow; it neither moves an owner nor creates a new
    // borrow of the root at MIR level.
    Carrier,
};

// How one operand uses its place, when lowering knows it directly
// (an explicit `ref` / `ref mut` expression). Unknown means the
// analysis infers the use from the instruction context and the
// place kind; see compiler/claw_ir/mir/analysis/mir_uses.h.
enum class MirUseKind {
    Unknown,
    Read,
    Borrow,
    BorrowMut,
    Move,
};

struct MirValue {
    std::string text;
    std::string type;
    bool isUnit = false;
    bool terminates = false;
    std::string bindingKey;
    std::vector<MirTemporaryDrop> borrowedOwners;
    MirPlaceKind placeKind = MirPlaceKind::Unknown;
    MirUseKind useKind = MirUseKind::Unknown;
    // Field/index projection of an owned value: the result is a
    // borrow of the owner's storage, never an owned temporary to
    // drop itself (indexing/field access does not move out).
    // Temporary owners behind it ride in borrowedOwners and drop
    // after the projection's last use.
    bool projectionBorrow = false;
    // Root owner + field/index path behind a projection temporary
    // (`holder.values`, `rows[0].name`): when the projection is
    // borrowed (`ref holder.values`), the borrow event names this
    // root at this path instead of an anonymous temporary.
    std::string borrowRootKey;
    std::string borrowRootName;
    MirPlaceKind borrowRootKind = MirPlaceKind::Unknown;
    std::string borrowPath;
    // Closure creation argument only: the capture is mutated
    // inside the closure, so its `ref mut T` spelling names
    // the environment slot, not a borrowed carrier value.
    bool mutatedCapture = false;
};

struct MirParam {
    std::string name;
    std::string type;
    AbiPassKind passKind = AbiPassKind::Unknown;
    MirPlaceKind placeKind = MirPlaceKind::Unknown;
    // Backend binding identity when the parameter is an outlined
    // closure parameter/capture: body identifiers carry the key of
    // the binding they resolved to, so the parameter definition
    // must carry the same key. Empty for ordinary fn parameters,
    // whose identity is the name.
    std::string bindingKey;
    // Outlined closure capture only: the capture is mutated
    // inside the closure, so its `ref mut T` spelling names the
    // environment slot that owns `T`. A carrier capture spelled
    // `ref mut T` (a `ref mut` binding captured read-only) has
    // this false: its slot holds a snapshot of the pointee bits
    // and must never drop the pointee. The spelling alone
    // cannot tell the two apart, so the flag travels with the
    // capture from outlining to the backend.
    bool mutatedCapture = false;
};

struct MirShapeField {
    std::string name;
    std::string type;
};

struct MirChoiceCase {
    std::string name;
    std::vector<std::string> payloadTypes;
};

struct MirPickCase {
    std::string tag;
    std::vector<std::string> bindings;
    std::string targetLabel;
    std::vector<std::string> bindingKeys;
    // Ownership category of each payload binding, aligned with
    // bindings: a ref/ref mut/carrier payload inherits the
    // scrutinee's borrow provenance (pick token inheritance),
    // an owned payload owns its data and inherits nothing.
    std::vector<MirPlaceKind> bindingPlaceKinds;
    // Aligned with bindings: true when the binding is a
    // read-only `ref payload` view into a borrowed scrutinee's
    // storage (pick over `ref`/`ref mut` choice). The backend
    // materializes the payload slot address, never a copy, and
    // no drop is scheduled for the binding.
    std::vector<bool> bindingBorrowed;
    // This case extracts an owned payload (or is a catch-all
    // that may match one), so the scrutinee place moves on
    // this edge. A payload-less/plain-payload case (`None`
    // of `Maybe[Wrap[Pool]]`) leaves the scrutinee live, so
    // a write-back on the consuming case plus this case
    // rejoins as initialized in the move dataflow.
    bool consumesScrutinee = true;
};

struct MirBindingInst {
    bool isMutable = false;
    std::string name;
    std::string type;
    std::optional<MirValue> init;
    std::string bindingKey;
    MirPlaceKind placeKind = MirPlaceKind::Unknown;
    // The binding type is plain data all the way down
    // (SemanticAnalyzer::isPlainCopyType): an initializer
    // read through a borrow copies out, so the binding is
    // not a borrow carrier even when the initializer value
    // is stamped Ref/RefMut/Carrier.
    bool plainCopyOut = false;
    IrSpan span;
};

struct MirStoreInst {
    std::string target;
    MirValue value;
    std::string targetBindingKey;
    // Assignment through a `ref mut` view: value is the inner value to
    // write through the borrow, not a new owner address for the slot.
    // Binding/result-slot stores keep this false (they store the
    // owner's address into a borrow object).
    bool throughBorrow = false;
    // The target slot holds plain data (see
    // MirBindingInst::plainCopyOut): storing a value read
    // through a borrow copies it out and rebinds no carrier.
    bool plainCopyOut = false;
    IrSpan span;
};

struct MirStoreFieldInst {
    MirValue object;
    std::string field;
    MirValue value;
    // The field/element slot holds plain data (see
    // MirBindingInst::plainCopyOut): a value read through a
    // borrow copies into the slot and the object acquires
    // no borrow provenance from it.
    bool plainCopyOut = false;
    IrSpan span;
};

struct MirReturnInst {
    MirValue value;
    // The declared return type is plain data (see
    // MirBindingInst::plainCopyOut): returning a value read
    // through a borrow copies it out, not an escape.
    bool plainCopyOut = false;
    IrSpan span;
};

struct MirDiscardInst {
    MirValue value;
    IrSpan span;
};

struct MirDropInst {
    std::string name;
    std::string type;
    std::string bindingKey;
    // The binding holds a value on some paths only (definite
    // assignment, ratified design decision 2026-12-22): drop only when its hidden
    // drop flag is set. Definite drops are unconditional.
    bool conditional = false;
    // Disposal drop of a scrutinee a consuming pick already took
    // ownership of (the wildcard leaf drops the whole choice
    // because no payload was extracted): the move dataflow must
    // not read it as drop-after-move. Set only by pick lowering
    // on the leaf that discards the scrutinee.
    bool afterConsume = false;
    IrSpan span;
};

// Hidden drop-flag store for one owned binding: set when a
// value is stored into the binding, cleared when the value is
// moved out. Only bindings that reach a conditional drop keep
// these stores; the emitter removes the rest.
struct MirDropFlagInst {
    std::string name;
    std::string bindingKey;
    bool value = false;
    IrSpan span;
};

struct MirBranchInst {
    MirValue condition;
    std::string trueLabel;
    std::string falseLabel;
    IrSpan span;
};

struct MirGotoInst {
    std::string targetLabel;
    IrSpan span;
};

struct MirScanInst {
    std::string itemName;
    std::string indexName;
    std::string itemType;
    MirValue iterable;
    std::string bodyLabel;
    std::string exitLabel;
    std::string itemBindingKey;
    std::string indexBindingKey;
    // The scan borrows the iterable owner (shared) for the whole
    // body: Vec/Array/Span/Set/Map/Queue/Str iterables, mirroring
    // the AST scan borrow token. The item binding is the borrow
    // carrier, so
    // mutating/moving/dropping the owner while the item is still
    // used is a borrow conflict at MIR level too.
    bool borrowsIterable = false;
    // Root owner binding behind an inline view iterable
    // (`scan byte over text.as_str()`, `scan x over holder.values`,
    // `scan x over values.span()`): the iterable value itself is
    // a temporary, so lowering stamps the binding the scan borrow
    // actually holds. A keyless root place (an ordinary fn
    // parameter, whose identity is its name) is stamped
    // "$place.<name>", the identity the borrow check maps keyless
    // parameter events to. Empty when the iterable is a plain
    // keyed binding (its own key is the root) or a
    // temporary/literal owner with no named root.
    std::string iterableRootKey;
    std::string iterableRootName;
    // Field/index path from the root to the iterable place
    // ("values", "rows.*"), for field-path borrow precision:
    // mutating a disjoint field of the root during the scan is
    // legal and must not conflict with the scan borrow.
    std::string iterablePath;
    // The scan provably enters its body at least once (a
    // non-empty range/vec/string literal; Array[T, N] with N > 0 is read
    // off the iterable type by the borrow gate). Lowering stamps
    // it from the same AST predicate the ownership checker
    // trusts, so first-arrival header liveness matches.
    bool mustEnter = false;
    IrSpan span;
};

struct MirScanInitInst {
    std::string stateKey;
    std::string itemName;
    std::string indexName;
    std::string itemType;
    MirValue iterable;
    std::string itemBindingKey;
    std::string indexBindingKey;
    bool borrowsIterable = false;
    std::string iterableRootKey;
    std::string iterableRootName;
    std::string iterablePath;
    IrSpan span;
};

struct MirPickInst {
    MirValue value;
    std::vector<MirPickCase> cases;
    // Lowering proved this pick consumes its scrutinee (a choice
    // whose payload owns data, mirroring the AST consume rule):
    // the scrutinee place moves here, payload bindings own the
    // extracted data, and a wildcard leaf drops the scrutinee
    // with MirDropInst::afterConsume. Plain-payload picks and
    // the `is` test leave this false and only read the scrutinee.
    bool consumesScrutinee = false;
    IrSpan span;
};

struct MirTryInst {
    MirValue value;
    std::string okName;
    std::string failName;
    std::string failLabel;
    bool autoPropagate = false;
    std::string okBindingKey;
    std::string failBindingKey;
    // `try` consumes its outcome value (the AST pass checks the
    // scrutinee in consuming position): an owned scrutinee place
    // moves here and the ok/fail binding owns the payload.
    bool consumesScrutinee = false;
    // Ownership category of the ok/fail payload bindings: a
    // ref/ref mut/carrier payload inherits the scrutinee's
    // borrow provenance, like a pick payload.
    MirPlaceKind okPlaceKind = MirPlaceKind::Unknown;
    MirPlaceKind failPlaceKind = MirPlaceKind::Unknown;
    IrSpan span;
};

struct MirChoiceMakeInst {
    std::string result;
    std::string type;
    std::string variantName;
    std::vector<MirValue> payloads;
    // The choice type carries a borrow in some variant
    // (`Maybe[Span[T]]`, `Maybe[Name[s]]`,
    // `Result[ref T, ArenaError]`), stamped at lowering from
    // the resolved type: a variant with no borrow payload
    // (`None`, `Fail(...)`) then records static provenance
    // instead of looking like an unknown call result, even
    // when the type spelling names a scoped view shape the
    // borrow gate cannot recognise from text alone.
    bool borrowCarrierResult = false;
    // Per payload: the payload slot holds plain data (see
    // MirBindingInst::plainCopyOut), so a payload read
    // through a borrow copies in and the result acquires
    // no borrow provenance from it.
    std::vector<bool> payloadPlainCopyOut;
    IrSpan span;
};

struct MirStopInst {
    std::string targetLabel;
    IrSpan span;
};

struct MirSkipInst {
    std::string targetLabel;
    IrSpan span;
};

struct MirExternalCallInfo {
    std::string dependencyRoot;
    std::string abi = "unknown";
    std::string linkageName;
    // True for an untyped dependency call (no signature exists
    // for it anywhere); false for a `foreign c` signature.
    bool opaqueResult = false;
};

struct MirCallInst {
    std::optional<std::string> result;
    std::string callee;
    std::vector<MirValue> args;
    std::string type;
    std::optional<std::string> builtinTag;
    std::optional<MirExternalCallInfo> externalInfo;
    std::optional<MirValue> builtinReceiver;
    // Module-qualified identity of the callee declaration
    // ("src.math::add"); empty for builtin/runtime/foreign calls.
    // `callee` stays the source spelling for diagnostics and format.
    std::string calleeSymbol;
    // When the result is a borrow of argument(s) (indices
    // into args, receiver included for methods) or of the
    // builtin receiver, lowering stamps every source in the
    // callee's return may-set so borrow provenance can
    // follow the result instead of counting it untracked.
    // `borrowSourceArg` keeps the first source for
    // single-source consumers; `borrowSourceArgs` is the
    // whole set the MIR gate records provenance from.
    std::optional<size_t> borrowSourceArg;
    std::vector<size_t> borrowSourceArgs;
    bool borrowFromReceiver = false;
    // Field/index paths (dot-joined, `*` for an index step)
    // each borrow source is confined to by the callee
    // return equation (`self.values.span()` through a
    // contract dispatch): provenance records the source
    // root at that path, so mutating a disjoint field while
    // the result lives is legal in the MIR gate exactly as
    // in the frontend. Keyed by args index;
    // `borrowReceiverPaths` is the receiver source. A
    // source with no entry borrows its whole root.
    std::map<size_t, std::vector<std::string>> borrowSourcePaths;
    std::vector<std::string> borrowReceiverPaths;
    // A closure call whose result carries borrowed storage: the
    // fn type does not say whether the borrow came from a capture
    // (the receiver's environment) or from a borrow-typed
    // argument, so provenance is the may-set of both.
    bool borrowFromClosureInputs = false;
    // The result is a static borrow (a view-returning fn/method
    // whose every return is static text): it borrows no owner.
    bool borrowStaticResult = false;
    // The result carries a borrow but its source may-set is
    // not body-proven: a contract/generic-bound method or an
    // export summary whose body walk could not prove the
    // exact set. Provenance is then the may-set of the
    // borrow-typed inputs (receiver and arguments, Fn-typed
    // included), mirroring the frontend multi-candidate guard:
    // a safe implementation can only hand back a borrow of a
    // borrow-typed input or a static, so an owner outside that
    // set is not borrowed by the result. An operator result
    // (`a + b -> Str`) is an implicit method call and carries
    // the same stamps, with the operands as its inputs. A
    // body-proven exact source, a proven static result, and a
    // closure call (its own may-set stamp above) never carry
    // this stamp. Builtin borrow returns stamp their exact
    // receiver (or static for `Default.default`); a foreign
    // call is scalar-only, so no borrow carrier can come from
    // one and its result stays unknown/conservative.
    bool borrowFromCandidateInputs = false;
    // A builtin element-returning call (`Vec.pop`,
    // `Map.remove`, `Vec.replace`, try_push hand-back) whose
    // result holds a closure (or a borrow carrier): the
    // element environment moves out with the result, so its
    // provenance is the result temp's own environment, not
    // the container place (mutating the container after a pop
    // cannot invalidate the popped closure, and rebinding a
    // carrier from the pop releases its previous owner).
    bool borrowEnvResult = false;
    IrSpan span;
    // Monomorphization type arguments of a generic call, and the
    // contract a method call resolved through (PRD section 22
    // points 1-3). The builtin tag names the staged lowering:
    // Generic.call, Generic.method, Show.show, Default.default.
    std::vector<std::string> typeArgs;
    std::string contractName;
    // Defining-module identity of that contract
    // (`src.lib::Runner`, `builtin::Show`): the spelling above is
    // the one in the call's module, so an import alias
    // (`Runner as Handler`) spells the same contract differently
    // at the bound and at the implementation. Dispatch
    // resolution keys on this identity, never the spelling.
    std::string contractIdentity;
    // Ownership category of each parameter, stamped at lowering
    // from the resolved signature (builtin, foreign, closure,
    // print/f-string, and user calls alike), aligned with args
    // (a non-builtin method receiver is args[0]). This is what
    // lets the move/borrow dataflow classify call arguments
    // whose callee has no MirFunction in the program: an owned
    // parameter moves, a ref/ref mut parameter borrows, a plain
    // parameter (print, f-string interpolation) only reads.
    // Unknown entries stay untracked and are counted as such.
    std::vector<MirPlaceKind> argParamKinds;
    // Same stamp for the builtin receiver position.
    MirPlaceKind receiverParamKind = MirPlaceKind::Unknown;
    // Implicit fn provenance store effects (ratified design decision,
    // 2026-12-26), stamped at lowering from the callee
    // signature: input `target`'s place may receive a
    // closure/carrier value borrowing from the `sources`
    // inputs (and claiming the named static Pool roots).
    // Input indices count the builtin receiver as 0 when
    // present, then the arguments; a user method's receiver
    // is args[0]. A proven callee stamps its exact may-set;
    // an unproven callee (contract dispatch, closure call)
    // stamps the conservative candidate set, and a builtin
    // storing method stamps its stored argument into the
    // receiver. The MIR gate records provenance from the
    // sources into the target place, so mutating a source
    // owner while the target container lives conflicts at
    // build exactly as in the frontend.
    struct StoreEffect {
        size_t target = 0;
        std::vector<size_t> sources;
        std::vector<std::string> staticClaims;
    };
    std::vector<StoreEffect> storeEffects;
};

struct MirFieldInst {
    std::string result;
    MirValue object;
    std::string field;
    std::string type;
    // Place address for a `ref mut` projection borrow: result holds
    // the field's address (type is the ref mut view type), not a copy.
    bool address = false;
    // The loaded field value itself carries a borrow (a
    // `ref[s] Str` view-shape field, a `Span`/`Str`/carrier
    // field, a nested view aggregate), stamped at lowering
    // from the resolved result type: the result temp's
    // provenance is the object place, at field-path
    // precision. Without the stamp only `ref`-spelled
    // projections recorded provenance and a scoped field
    // load counted untracked.
    bool borrowResult = false;
    IrSpan span;
};

struct MirIndexInst {
    std::string result;
    MirValue object;
    MirValue index;
    std::string type;
    // Same place-address form as MirFieldInst::address.
    bool address = false;
    // Same borrow-carrying result stamp as
    // MirFieldInst::borrowResult (a byte-range `Str` view, a
    // carrier element): provenance is the object place.
    bool borrowResult = false;
    IrSpan span;
};

struct MirStoreIndexInst {
    MirValue object;
    MirValue index;
    MirValue value;
    // The element slot holds plain data (see
    // MirBindingInst::plainCopyOut): a value read through a
    // borrow copies into the element and the object acquires
    // no borrow provenance from it.
    bool plainCopyOut = false;
    IrSpan span;
};

// Overflow policy of one arithmetic instruction (PRD section 22
// point 13): ordinary integer operators panic on overflow in every
// mode, including release. Panic marks the instructions a backend
// must guard; None is everything else (floats follow IEEE 754,
// bitwise/comparison/shift-right cannot overflow, shift-left can
// (a discarded nonzero bit or a crossed sign boundary), and the explicit
// checked_*/wrapping_*/saturating_* methods carry their policy in
// the builtin tag instead). A backend may drop a guard it proves
// unreachable, never the policy.
enum class OverflowCheck {
    None,
    Panic,
};

struct MirUnaryInst {
    std::string result;
    std::string op;
    MirValue operand;
    std::string type;
    OverflowCheck overflow = OverflowCheck::None;
    IrSpan span;
};

struct MirBinaryInst {
    std::string result;
    std::string op;
    MirValue left;
    MirValue right;
    std::string type;
    OverflowCheck overflow = OverflowCheck::None;
    IrSpan span;
};

using MirInst = std::variant<
    MirBindingInst,
    MirStoreInst,
    MirStoreFieldInst,
    MirReturnInst,
    MirDiscardInst,
    MirDropInst,
    MirDropFlagInst,
    MirBranchInst,
    MirGotoInst,
    MirScanInitInst,
    MirScanInst,
    MirPickInst,
    MirTryInst,
    MirChoiceMakeInst,
    MirStopInst,
    MirSkipInst,
    MirCallInst,
    MirFieldInst,
    MirIndexInst,
    MirStoreIndexInst,
    MirUnaryInst,
    MirBinaryInst>;

struct MirBlock {
    std::string label;
    std::optional<std::string> rawRegion;
    std::vector<MirInst> insts;
    // Span of the construct that opened the block (raw/if/loop/...).
    IrSpan span;
};

struct MirFunction {
    std::string name;
    std::string moduleName;
    // Generic template data (PRD section 22 points 1-2): type
    // parameters and bounds of a generic fn or generic implements
    // method, plus the contract a method implements. A function
    // with type parameters is a template, not a callable symbol;
    // admission rejects it by name until monomorphization lowering
    // exists.
    std::vector<std::string> typeParams;
    std::vector<BoundInfo> bounds;
    std::string contractName;
    // Defining-module identity of `contractName` (see
    // MirCallInst::contractIdentity): an implementation written
    // through an import alias carries the alias spelling here
    // and the defining module's identity beside it.
    std::string contractIdentity;
    size_t spanLine = 0;
    size_t spanColumn = 0;
    std::vector<MirParam> params;
    std::string returnType;
    AbiPassKind returnPassKind = AbiPassKind::Unknown;
    SymbolLinkInfo linkage;
    std::vector<MirBlock> blocks;
};

struct MirShape {
    std::string name;
    bool isViewShape = false;
    std::string scopeParamName;
    std::vector<std::string> typeParams;
    // `@derive`d contracts and auto-derived Send/Sync facts
    // ("true", "false", or "if T: Send") of PRD section 22 point 3.
    std::vector<std::string> derivedContracts;
    std::string sendFact;
    std::string syncFact;
    std::vector<MirShapeField> fields;
    SymbolLinkInfo linkage;
    std::optional<TypeLayoutInfo> layout;
};

struct MirChoice {
    std::string name;
    std::vector<std::string> typeParams;
    std::vector<std::string> derivedContracts;
    std::string sendFact;
    std::string syncFact;
    std::vector<MirChoiceCase> cases;
    SymbolLinkInfo linkage;
    std::optional<TypeLayoutInfo> layout;
};

struct MirStatic {
    std::string name;
    std::string type;
    std::string value;
    AbiPassKind passKind = AbiPassKind::Unknown;
    SymbolLinkInfo link;
};

using MirDecl = std::variant<MirFunction, MirShape, MirChoice, MirStatic>;

struct MirModule {
    std::string name;
    // Source file this module was lowered from; empty when the
    // caller did not know it (hand-built MIR in tests). A MIR
    // finding in this module points its diagnostic here, so a
    // finding in an imported module names that module's file in
    // every command (check, build, lir, llvm), not the entry file
    // the span's line/column do not belong to.
    std::string sourcePath;
    std::vector<MirDecl> decls;
};

struct MirProgram {
    std::string entryModule;
    std::string entrySymbol;
    std::vector<MirModule> modules;
};

struct MirUnitView {
    const ModuleDecl* module = nullptr;
    const SemanticAnalyzer* sema = nullptr;
    const OwnershipResult* ownership = nullptr;
    // Source file of this unit, carried into MirModule::sourcePath
    // by buildMirProgram; empty when unknown.
    std::string sourcePath;
};

class MirEmitter {
public:
    explicit MirEmitter(const SemanticAnalyzer& sema, const OwnershipResult* ownership = nullptr);

    MirModule lowerModule(const ModuleDecl* module) const;
    // Outline one closure body as a synthetic MIR function in the
    // enclosing module (captures first, then the closure
    // parameters) and queue it for the module being lowered.
    // Returns the synthetic name, which no source identifier can
    // spell, so it never collides with a user function.
    std::string outlineClosure(
        const ClosureExpr* closure, std::string_view moduleName) const;
    std::string emit(const ModuleDecl* module) const;
    bool blockDefinitelyTerminates(const BlockStmt* block) const;
    bool stmtDefinitelyTerminates(const Stmt* stmt) const;
    bool exprDefinitelyTerminates(const Expr* expr) const;

private:
    const SemanticAnalyzer& sema;
    const OwnershipResult* ownership = nullptr;
    // Outlined closure bodies collected while lowering one module;
    // drained into that module's declarations by lowerModule.
    mutable std::vector<MirFunction> outlinedClosures;
    mutable int nextClosureId = 0;

    std::optional<MirDecl> lowerDecl(const Decl* decl, std::string_view moduleName) const;
    MirFunction lowerFn(const FnDecl* fn, std::string_view moduleName, std::string_view overrideName = "") const;
    MirShape lowerShape(const ShapeDecl* shape, std::string_view moduleName) const;
    MirChoice lowerChoice(const ChoiceDecl* choice, std::string_view moduleName) const;
    MirStatic lowerStatic(const StaticDecl* stat, std::string_view moduleName) const;
};

MirProgram buildMirProgram(std::string_view entryModule, const std::vector<MirUnitView>& units);
std::string formatMirModule(const MirModule& module);
std::string formatMirProgram(const MirProgram& program);
std::string emitMirProgram(std::string_view entryModule, const std::vector<MirUnitView>& units);

} // namespace claw::frontend
