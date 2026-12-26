#pragma once

// Helper internal lowering MIR, dipakai bersama file mir/*.cpp.
#include "claw_ir/mir/mir.h"

#include "claw_ownership/ownership.h"
#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace claw::frontend {

namespace mir_detail {

struct LoopTargets {
    std::string continueLabel;
    std::string breakLabel;
};

struct FunctionLoweringContext {
    const SemanticAnalyzer& sema;
    const OwnershipResult* ownership = nullptr;
    const MirEmitter* emitter = nullptr;
    MirFunction function;
    int nextTemp = 0;
    int nextBlock = 0;
    int nextRawRegion = 0;
    IrSpan currentSpan;
    std::vector<LoopTargets> loopStack;
    // Temporary owners borrowed by live scan iterables, innermost
    // last: dropped at scan exit and on return/try-fail unwind from
    // inside the body, so scanning a temporary view cannot leak
    // its owner.
    std::vector<std::vector<MirTemporaryDrop>> scanTemporaryDrops;
    std::vector<std::string> rawRegionStack;
    // Outlined closure body: identities (binding key, or name when
    // keyless) of captures the body assigns to. Their outlined
    // parameter is `ref mut T` into the environment slot, so an
    // assignment to one lowers as a store through that borrow.
    std::unordered_set<std::string> mutatedCaptureIdentities;
    bool isOutlinedClosure = false;
    // Compound field-through-place assignment
    // (`hs[i].n += bump(ref mut hs)`): the place index is
    // evaluated once for the old-value load, but the element
    // address must be recomputed after the right-hand side,
    // which may grow the owner and move its buffer. While
    // savingPlaceIndexes is set, lowerBorrowPlace records
    // each index value here keyed by its AST node; the
    // recomputation reuses it instead of re-evaluating the
    // index expression.
    std::unordered_map<const Expr*, MirValue> savedPlaceIndexes;
    bool savingPlaceIndexes = false;

    std::string tempName() {
        return "%t" + std::to_string(nextTemp++);
    }

    std::string blockName(const std::string& prefix) {
        return prefix + "_" + std::to_string(nextBlock++);
    }

    std::string rawRegionName() {
        return "raw_region_" + std::to_string(nextRawRegion++);
    }

    size_t addBlock(const std::string& label) {
        function.blocks.push_back(MirBlock{label, currentRawRegion(), {}, currentSpan});
        return function.blocks.size() - 1;
    }

    const LoopTargets* currentLoop() const {
        return loopStack.empty() ? nullptr : &loopStack.back();
    }

    std::optional<std::string> currentRawRegion() const {
        return rawRegionStack.empty() ? std::nullopt : std::optional<std::string>(rawRegionStack.back());
    }
};

// RAII: instructions appended while lowering one AST node carry
// that node's span; nested nodes restore the enclosing span after.
struct SpanGuard {
    FunctionLoweringContext& context;
    IrSpan previous;
    SpanGuard(FunctionLoweringContext& context_, const SourceSpan& span)
        : context(context_), previous(context_.currentSpan) {
        if (span.line != 0) {
            context.currentSpan = IrSpan{span.line, span.column};
        }
    }
    ~SpanGuard() { context.currentSpan = previous; }
    SpanGuard(const SpanGuard&) = delete;
    SpanGuard& operator=(const SpanGuard&) = delete;
};

std::string quoted(const std::string& text);

// Sealed fallback: a node kind sema accepts but MIR does not lower
// is a compiler bug, reported by name instead of flowing a
// placeholder value ("<unknown_init>", "<unsupported>", ...) into
// the program. `what` is a noun phrase ("statement", "assignment
// target", ...). Never reachable for a sema-accepted program
// today; each call site audits why.
[[noreturn]] void throwMirInternal(SourceSpan span, std::string_view what);

std::string binaryOpName(const std::string& op, SourceSpan span);

// Overflow policy stamps (PRD section 22 point 13) from the MIR op
// name and the (possibly ref-spelled) result/operand type names.
OverflowCheck overflowCheckForBinary(const std::string& op, const std::string& type);
OverflowCheck overflowCheckForUnary(
    const std::string& op, const std::string& operandType, const std::string& resultType);

std::vector<MirModule> canonicalizeModuleOrder(std::vector<MirModule> modules, std::string_view entryModule);

std::string exprType(const SemanticAnalyzer& sema, const Expr* expr);

// Ownership category stamp for MIR values/params/bindings; nullptr
// (unresolved type) stamps Unknown and analyses stay conservative.
MirPlaceKind mirPlaceKind(const ResolvedType* type);

const std::vector<DropAction>* dropsBeforeStmt(const OwnershipResult* ownership, const Stmt* stmt);

const std::vector<DropAction>* dropsAtBlockEnd(const OwnershipResult* ownership, const BlockStmt* block);

// Emit the hidden drop-flag clears ownership recorded at this
// expression (the exact move-out point of an owned binding).
void appendDropFlagClears(
    FunctionLoweringContext& context, size_t blockIndex, const Expr* expr);

std::string calleeText(const Expr* expr);

std::string tailSegment(std::string_view text);

std::string receiverSegment(std::string_view text);

std::optional<MirExternalCallInfo> externalCallInfo(
    const SemanticAnalyzer& sema,
    const CallExpr* call,
    std::string_view callee,
    const std::string& type);

std::optional<std::string> builtinCallTag(const SemanticAnalyzer& sema, const CallExpr* call);

SymbolLinkInfo localLinkInfo(std::string_view moduleName, std::string_view name, bool isShared);

void appendInst(FunctionLoweringContext& context, size_t blockIndex, MirInst inst);

bool hasOwnedTupleField(const ResolvedType& type);

bool hasBorrowedStorage(const ResolvedType& type);

// Stamp the root owner + field/index path behind a projection
// result value, for every projection (not only owned/borrowed
// storage): `ref view[0]` and `ref cfg.db.port` must name their
// root for borrow provenance even when the element is plain.
void stampBorrowRoot(
    MirValue& result, const MirValue& object, const std::string& segment);

// Stamp a result temp's place kind when its type is a borrow
// or carrier (ref/ref mut/Span/Str/Maybe[ref T]/view
// aggregate): provenance consumers key on the kind, and a
// temp whose kind stayed Unknown was invisible to them even
// when its production recorded a source. Owned/plain results
// keep Unknown so move/drop classification is unchanged.
void stampBorrowPlaceKind(MirValue& result, const ResolvedType* type);

// True when returning `expr` copies plain data out of a
// borrow: the value type peeled of its view is plain-copy
// data and is exactly the declared return type, so the
// return slot holds a copy, not the borrow. A declared
// `ref T` return never matches (the peeled spelling drops
// the view), so a genuine borrow return keeps its escape
// check.
bool plainCopyOutReturn(
    const SemanticAnalyzer& sema,
    const FunctionLoweringContext& context, const Expr* expr);

void appendUniqueTemporaryDrop(std::vector<MirTemporaryDrop>& drops, const MirTemporaryDrop& drop);

void appendUniqueTemporaryDrop(std::vector<MirTemporaryDrop>& drops, const MirValue& value);

void appendTemporaryDrops(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::vector<MirTemporaryDrop>& drops);

bool methodReturnsBorrowFromReceiver(const MethodSignature& method);

bool callReturnsBorrowFromArgument(
    const FunctionSignature* signature,
    const MethodSignature* method,
    size_t argumentIndex);

// Every return of the callee is a static borrow (source index
// SIZE_MAX in declaration analysis): the result borrows no owner.
bool callReturnsStaticBorrow(const FunctionSignature* signature);

void appendDropForValue(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::string& name,
    const ResolvedType& type,
    const std::string& bindingKey = {},
    bool conditional = false,
    bool afterConsume = false);

void lowerTuplePickPattern(
    const PickPattern* pattern,
    const MirValue& tupleValue,
    const ResolvedType& tupleType,
    FunctionLoweringContext& context,
    size_t blockIndex);

// True when a branch pattern nests a variant/tuple pattern inside
// another pattern, so lowering needs the decision tree below instead
// of the flat single-switch form.
bool pickPatternHasNested(const PickPattern* pattern, bool topLevel = true);

// True when a value of this type owns data anywhere inside it
// (including a nested choice payload such as Maybe[String]).
bool pickTypeContainsOwned(const SemanticAnalyzer& sema, const ResolvedType& type);

// True when this pick consumes its scrutinee, mirroring the AST
// ownership consume rule: a choice whose payload owns data, or a
// tuple pattern destructuring owned fields. A borrowed scrutinee
// is never consumed: its owned payloads bind as `ref payload`.
bool pickConsumesScrutinee(
    const SemanticAnalyzer& sema,
    const ResolvedType& pickedType,
    const std::vector<PickBranch>& branches);

// Per-branch form of the same rule, mirroring
// OwnershipChecker::pickBranchConsumesScrutinee.
bool pickBranchConsumesScrutinee(
    const SemanticAnalyzer& sema,
    const ResolvedType& pickedType,
    const std::vector<PickBranch>& branches, size_t branchIndex);

// Positional payload bindings for a flat variant branch: one entry
// per payload pattern, "_" for a discarded payload.
std::pair<std::vector<std::string>, std::vector<std::string>> flatPickCaseBindings(
    const PickBranch& branch);

// Ownership category of each flat payload binding of one branch,
// aligned with flatPickCaseBindings: the variant payload types of
// the picked type, substituted. Unknown when the variant or the
// picked type cannot be resolved.
std::vector<MirPlaceKind> flatPickCaseBindingKinds(
    const SemanticAnalyzer& sema,
    const ResolvedType* pickedType,
    const PickBranch& branch);

// Aligned with flatPickCaseBindings: true when the payload
// binding is a `ref payload` view because the scrutinee is
// borrowed and the payload contains owned data.
std::vector<bool> flatPickCaseBindingBorrowed(
    const SemanticAnalyzer& sema,
    const ResolvedType* pickedType,
    const PickBranch& branch);

// Lowers a pick with nested patterns as a decision tree of flat
// MirPickInst switches over payload temporaries. `lowerLeaf` lowers
// one branch body into the given label and returns whether control
// can fall through to the join. A branch body may be lowered more
// than once when a wildcard/binding row covers several cases; each
// copy is on a disjoint path.
bool lowerPickDecisionTree(
    const SemanticAnalyzer& sema,
    FunctionLoweringContext& context,
    size_t blockIndex,
    const MirValue& value,
    const ResolvedType& pickedType,
    const std::vector<PickBranch>& branches,
    const std::function<bool(const BlockStmt* body, const std::string& label)>& lowerLeaf);

void lowerTupleBindingPattern(
    const PickPattern* pattern,
    const MirValue& tupleValue,
    const ResolvedType& tupleType,
    FunctionLoweringContext& context,
    size_t blockIndex);

void appendDropInsts(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::vector<DropAction>* drops);

size_t lowerBlock(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const BlockStmt* block,
    const std::string& label,
    FunctionLoweringContext& context,
    const std::string& fallthroughLabel,
    const MirEmitter& emitter);

bool lowerValueBlock(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const BlockStmt* block,
    const std::string& label,
    const std::string& fallthroughLabel,
    const std::string& resultName,
    bool storeResult,
    FunctionLoweringContext& context,
    const MirEmitter& emitter);

MirValue lowerExpr(
    const SemanticAnalyzer& sema,
    const Expr* expr,
    FunctionLoweringContext& context,
    size_t& blockIndex);

// Lowers a borrowed projection place (`local.db.port`,
// `values[0]`, `hs[0]`) to explicit place-address
// instructions typed `viewType`; nullopt for non-places.
// Field stores through an element (`hs[0].s = ...`,
// `view[0].s = ...`) lower their object through this so
// the store lands in the owner's element storage instead
// of a loaded copy.
std::optional<MirValue> lowerBorrowPlace(
    const SemanticAnalyzer& sema,
    const Expr* expr,
    const std::string& viewType,
    FunctionLoweringContext& context,
    size_t& blockIndex,
    bool mutableBorrow);

// Closure creation: outline the body (mir_closure.cpp) and emit the
// Closure.create / Closure.create_move builtin call carrying the
// capture values; the callee symbol names the outlined body.
MirValue lowerClosureExpr(
    const SemanticAnalyzer& sema,
    const ClosureExpr* closure,
    FunctionLoweringContext& context,
    size_t& blockIndex);

std::optional<size_t> lowerStmt(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const Stmt* stmt,
    FunctionLoweringContext& context,
    size_t currentBlockIndex,
    const MirEmitter& emitter);

bool blockDefinitelyTerminatesImpl(const MirEmitter& emitter, const BlockStmt* block);

bool stmtDefinitelyTerminatesImpl(const MirEmitter& emitter, const Stmt* stmt);

} // namespace mir_detail

} // namespace claw::frontend
