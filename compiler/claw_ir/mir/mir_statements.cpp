#include "claw_ir/mir/mir_internal.h"

#include "claw_frontend/ast/range_literal.h"

#include <algorithm>

namespace claw::frontend {

using namespace mir_detail;

namespace mir_detail {

std::optional<size_t> lowerStmt(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const Stmt* stmt,
    FunctionLoweringContext& context,
    size_t currentBlockIndex,
    const MirEmitter& emitter) {
    const SpanGuard spanGuard(context, stmt ? stmt->span : SourceSpan{});
    if (auto* bind = dynamic_cast<const BindingStmt*>(stmt)) {
        if (bind->tuplePattern) {
            if (!bind->value) {
                return currentBlockIndex;
            }
            const auto* tupleType = sema.lookupExprType(bind->value.get());
            MirValue tupleValue = lowerExpr(sema, bind->value.get(), context, currentBlockIndex);
            if (tupleValue.terminates) {
                return std::nullopt;
            }
            if (tupleType) {
                lowerTupleBindingPattern(bind->tuplePattern.get(), tupleValue, *tupleType, context, currentBlockIndex);
            }
            return currentBlockIndex;
        }

        const auto bindingIt = sema.result().bindingTypes.find(bind);
        const std::string type = bindingIt != sema.result().bindingTypes.end()
            ? bindingIt->second.describeQualified()
            : std::string("<unknown>");
        std::optional<MirValue> init;
        if (bind->value) {
            init = lowerExpr(sema, bind->value.get(), context, currentBlockIndex);
            if (init->terminates) {
                return std::nullopt;
            }
        }
        MirBindingInst bindingInst{
            bind->isMutable, bind->name, type, init, bind->backendBindingKey,
            bindingIt != sema.result().bindingTypes.end()
                ? mirPlaceKind(&bindingIt->second)
                : MirPlaceKind::Unknown};
        bindingInst.plainCopyOut =
            bindingIt != sema.result().bindingTypes.end() &&
            sema.isPlainCopyType(bindingIt->second);
        appendInst(context, currentBlockIndex, std::move(bindingInst));
        if (bindingIt != sema.result().bindingTypes.end() &&
            bindingIt->second.isOwned() && !bindingIt->second.isView()) {
            appendInst(context, currentBlockIndex, MirDropFlagInst{
                bind->name, bind->backendBindingKey, init.has_value()});
        }
        return currentBlockIndex;
    }

    if (auto* assign = dynamic_cast<const AssignStmt*>(stmt)) {
        MirValue value;
        std::optional<MirValue> compoundMemberObject;
        bool compoundPlaceObject = false;
        std::unordered_map<const Expr*, MirValue> savedOuterPlaceIndexes;
        std::optional<MirValue> indexedObject;
        std::optional<MirValue> indexedIndex;
        if (assign->op == "=") {
            if (auto* index = dynamic_cast<const IndexExpr*>(assign->target.get())) {
                indexedObject = lowerExpr(sema, index->object.get(), context, currentBlockIndex);
                if (indexedObject->terminates) {
                    return std::nullopt;
                }
                indexedIndex = lowerExpr(sema, index->index.get(), context, currentBlockIndex);
                if (indexedIndex->terminates) {
                    return std::nullopt;
                }
            }
            value = lowerExpr(sema, assign->value.get(), context, currentBlockIndex);
            if (value.terminates) {
                return std::nullopt;
            }
        } else {
            const std::string binaryOperator = assign->op.substr(0, assign->op.size() - 1);
            MirValue oldValue;
            if (auto* ident = dynamic_cast<const IdentExpr*>(assign->target.get())) {
                oldValue = MirValue{
                    ident->name,
                    exprType(sema, assign->target.get()),
                    false,
                    false,
                    ident->backendBindingKey};
                oldValue.placeKind =
                    mirPlaceKind(sema.lookupExprType(assign->target.get()));
            } else if (auto* member = dynamic_cast<const MemberExpr*>(assign->target.get())) {
                // `hs[0].n += 1`: the object is an element
                // place, lowered as its address so the field
                // load and the store below name the owner's
                // element storage, not a loaded copy.
                if (dynamic_cast<const IndexExpr*>(member->object.get()) ||
                    dynamic_cast<const MemberExpr*>(member->object.get())) {
                    compoundPlaceObject = true;
                    savedOuterPlaceIndexes = context.savedPlaceIndexes;
                    context.savedPlaceIndexes.clear();
                    context.savingPlaceIndexes = true;
                    const std::string objectType =
                        exprType(sema, member->object.get());
                    const std::string viewType =
                        objectType.rfind("ref mut ", 0) == 0 ||
                                objectType.rfind("ref ", 0) == 0
                            ? objectType
                            : "ref mut " + objectType;
                    compoundMemberObject = lowerBorrowPlace(
                        sema, member->object.get(), viewType, context,
                        currentBlockIndex, true);
                    context.savingPlaceIndexes = false;
                }
                if (!compoundMemberObject.has_value()) {
                    compoundMemberObject = lowerExpr(sema, member->object.get(), context, currentBlockIndex);
                }
                if (compoundMemberObject->terminates) {
                    return std::nullopt;
                }
                const std::string oldResult = context.tempName();
                appendInst(context, currentBlockIndex, MirFieldInst{
                    oldResult, *compoundMemberObject, member->member, exprType(sema, assign->target.get())});
                oldValue = MirValue{oldResult, exprType(sema, assign->target.get()), false};
            } else if (auto* index = dynamic_cast<const IndexExpr*>(assign->target.get())) {
                indexedObject = lowerExpr(sema, index->object.get(), context, currentBlockIndex);
                if (indexedObject->terminates) {
                    return std::nullopt;
                }
                indexedIndex = lowerExpr(sema, index->index.get(), context, currentBlockIndex);
                if (indexedIndex->terminates) {
                    return std::nullopt;
                }
                const std::string oldResult = context.tempName();
                appendInst(context, currentBlockIndex, MirIndexInst{
                    oldResult, *indexedObject, *indexedIndex, exprType(sema, assign->target.get())});
                oldValue = MirValue{oldResult, exprType(sema, assign->target.get()), false};
            } else {
                // Sema rejects every target that is not a name, a
                // field, or an index ("Unsupported assignment
                // target"), so this is a lowering gap.
                throwMirInternal(assign->span, "assignment target");
            }

            const MirValue right = lowerExpr(sema, assign->value.get(), context, currentBlockIndex);
            if (right.terminates) {
                return std::nullopt;
            }
            const std::string result = context.tempName();
            const std::string type = exprType(sema, assign->target.get());
            const std::string opName = binaryOpName(binaryOperator, assign->span);
            appendInst(context, currentBlockIndex, MirBinaryInst{
                result, opName, oldValue, right, type,
                overflowCheckForBinary(opName, type)});
            value = MirValue{result, type, false};
            if (compoundPlaceObject) {
                // Recompute the element address after the
                // right-hand side: it may have grown the
                // owner (`hs[0].n += bump(ref mut hs)`) and
                // moved the buffer under the address the
                // old-value load used. The saved index values
                // keep the place evaluation single; the object
                // chain reloads its header at the fresh
                // address instruction.
                if (auto* member =
                        dynamic_cast<const MemberExpr*>(assign->target.get())) {
                    const std::string objectType =
                        exprType(sema, member->object.get());
                    const std::string viewType =
                        objectType.rfind("ref mut ", 0) == 0 ||
                                objectType.rfind("ref ", 0) == 0
                            ? objectType
                            : "ref mut " + objectType;
                    if (auto fresh = lowerBorrowPlace(
                            sema, member->object.get(), viewType,
                            context, currentBlockIndex, true);
                        fresh.has_value() && !fresh->terminates) {
                        compoundMemberObject = fresh;
                    }
                }
                context.savedPlaceIndexes = savedOuterPlaceIndexes;
            }
        }
        appendDropInsts(context, currentBlockIndex, dropsBeforeStmt(ownership, stmt));
        if (auto* ident = dynamic_cast<const IdentExpr*>(assign->target.get())) {
            // Assigning a value to a `ref mut` view writes
            // through the borrow when the shared sema predicate
            // says so (an owned/plain replacement, or a plain
            // value copying out of another borrow in the swap
            // form `a = b`); an explicit `ref mut` borrow
            // creation acquires a deferred carrier (`val r:
            // ref mut T; r = ref mut x`, ratified design decision 2026-12-22) and
            // stores into the carrier itself. Mark the store
            // explicitly instead of letting backends guess
            // from store order.
            const ResolvedType* targetResolved =
                sema.lookupExprType(assign->target.get());
            const ResolvedType* valueResolved =
                sema.lookupExprType(assign->value.get());
            const auto* rhsBorrow =
                dynamic_cast<const BorrowExpr*>(assign->value.get());
            // A mutated move capture in an outlined closure body
            // assigns through its environment slot (`ref mut T`
            // parameter), even though the source type is plain T.
            const std::string targetIdentity = ident->backendBindingKey.empty()
                ? ident->name
                : ident->backendBindingKey;
            const bool throughBorrow =
                (targetResolved && valueResolved &&
                 (assign->op != "="
                      ? targetResolved->viewKind == "ref mut"
                      : sema.isRefMutWriteThrough(
                            *targetResolved, *valueResolved,
                            rhsBorrow && rhsBorrow->isMutable))) ||
                context.mutatedCaptureIdentities.contains(targetIdentity);
            MirStoreInst storeInst{
                ident->name, value, ident->backendBindingKey, throughBorrow};
            if (targetResolved) {
                // The slot that receives the value: the
                // pointee for a write-through, the binding
                // itself otherwise. Plain data there means a
                // value read through a borrow copies out.
                ResolvedType slotType = *targetResolved;
                if (throughBorrow) {
                    if (const auto pointee =
                            sema.refMutPointeeType(slotType)) {
                        slotType = *pointee;
                    } else {
                        slotType.viewKind.clear();
                        slotType.viewScope.clear();
                    }
                }
                storeInst.plainCopyOut =
                    sema.isPlainCopyType(slotType);
            }
            appendInst(context, currentBlockIndex, std::move(storeInst));
            const ResolvedType* assignedType = sema.lookupExprType(assign->target.get());
            if (assign->op == "=" && !throughBorrow && assignedType &&
                assignedType->isOwned() && !assignedType->isView()) {
                appendInst(context, currentBlockIndex, MirDropFlagInst{
                    ident->name, ident->backendBindingKey, true});
            }
            return currentBlockIndex;
        }
        if (auto* member = dynamic_cast<const MemberExpr*>(assign->target.get())) {
            // `hs[0].s = ...` / `view[0].s = ...`: lower the
            // element object as its place address (the same
            // form a `ref mut hs[0]` borrow takes) so the
            // field store drops the old field and writes the
            // new one in the owner's element storage. A plain
            // field object (`holder.s = ...`) keeps the
            // ordinary object lowering; a nested field object
            // is rejected in sema before lowering.
            std::optional<MirValue> placeObject = compoundMemberObject;
            if (!placeObject.has_value() &&
                (dynamic_cast<const IndexExpr*>(member->object.get()) ||
                 dynamic_cast<const MemberExpr*>(member->object.get()))) {
                const std::string objectType =
                    exprType(sema, member->object.get());
                const std::string viewType =
                    objectType.rfind("ref mut ", 0) == 0 ||
                            objectType.rfind("ref ", 0) == 0
                        ? objectType
                        : "ref mut " + objectType;
                placeObject = lowerBorrowPlace(
                    sema, member->object.get(), viewType, context,
                    currentBlockIndex, true);
            }
            const MirValue object = placeObject.has_value()
                ? *placeObject
                : lowerExpr(sema, member->object.get(), context, currentBlockIndex);
            MirStoreFieldInst storeField{object, member->member, value};
            if (const ResolvedType* objectType =
                    sema.lookupExprType(member->object.get())) {
                if (const auto declared =
                        sema.declaredFieldType(*objectType, member->member)) {
                    storeField.plainCopyOut =
                        sema.isPlainCopyType(*declared);
                }
            }
            appendInst(context, currentBlockIndex, std::move(storeField));
            return currentBlockIndex;
        }
        if (dynamic_cast<const IndexExpr*>(assign->target.get())) {
            MirStoreIndexInst storeIndex{
                *indexedObject, *indexedIndex, value};
            if (const ResolvedType* elementType =
                    sema.lookupExprType(assign->target.get())) {
                ResolvedType slotType = *elementType;
                slotType.viewKind.clear();
                slotType.viewScope.clear();
                storeIndex.plainCopyOut =
                    sema.isPlainCopyType(slotType);
            }
            appendInst(
                context, currentBlockIndex, std::move(storeIndex));
            return currentBlockIndex;
        }
        // Same seal as the compound form above: sema admits only
        // name/field/index targets.
        throwMirInternal(assign->span, "assignment target");
    }

    if (auto* returnStmt = dynamic_cast<const ReturnStmt*>(stmt)) {
        const MirValue value = returnStmt->value
            ? lowerExpr(sema, returnStmt->value.get(), context, currentBlockIndex)
            : MirValue{"unit", "Unit", true};
        if (value.terminates) {
            return std::nullopt;
        }
        const auto* returnType = returnStmt->value ? sema.lookupExprType(returnStmt->value.get()) : nullptr;
        if (returnType && returnType->name == "Never") {
            return std::nullopt;
        }
        appendDropInsts(context, currentBlockIndex, dropsBeforeStmt(ownership, stmt));
        for (auto it = context.scanTemporaryDrops.rbegin();
             it != context.scanTemporaryDrops.rend(); ++it) {
            appendTemporaryDrops(context, currentBlockIndex, *it);
        }
        MirReturnInst returnInst{value};
        returnInst.plainCopyOut =
            plainCopyOutReturn(sema, context, returnStmt->value.get());
        appendInst(context, currentBlockIndex, std::move(returnInst));
        return std::nullopt;
    }

    if (auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
        const MirValue value = lowerExpr(sema, exprStmt->expr.get(), context, currentBlockIndex);
        if (value.terminates) {
            return std::nullopt;
        }
        const auto* exprType = exprStmt->expr ? sema.lookupExprType(exprStmt->expr.get()) : nullptr;
        if (exprType && exprType->name == "Never") {
            return std::nullopt;
        }
        if (!value.isUnit) {
            appendInst(context, currentBlockIndex, MirDiscardInst{value});
            appendTemporaryDrops(context, currentBlockIndex, value.borrowedOwners);
            if (exprType && exprType->isOwned() &&
                (exprType->name == "Anchor" || exprType->name == "Fn") &&
                !value.projectionBorrow &&
                !sema.isPlaceExpression(exprStmt->expr.get())) {
                appendInst(context, currentBlockIndex, MirDropInst{value.text, exprType->describeQualified()});
            }
        }
        return currentBlockIndex;
    }

    if (auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
        const MirValue condition = lowerExpr(sema, ifStmt->condition.get(), context, currentBlockIndex);
        if (condition.terminates) {
            return std::nullopt;
        }
        const std::string thenLabel = context.blockName("if_then");
        if (ifStmt->elseBlock) {
            const std::string elseLabel = context.blockName("if_else");
            const bool thenTerminates = emitter.blockDefinitelyTerminates(ifStmt->thenBlock.get());
            const bool elseTerminates = emitter.blockDefinitelyTerminates(ifStmt->elseBlock.get());
            const bool needsJoin = !thenTerminates || !elseTerminates;
            const std::string joinLabel = needsJoin ? context.blockName("if_join") : std::string{};
            appendInst(context, currentBlockIndex, MirBranchInst{condition, thenLabel, elseLabel});
            lowerBlock(sema, ownership, ifStmt->thenBlock.get(), thenLabel, context, needsJoin ? joinLabel : std::string{}, emitter);
            lowerBlock(sema, ownership, ifStmt->elseBlock.get(), elseLabel, context, needsJoin ? joinLabel : std::string{}, emitter);
            if (!needsJoin) {
                return std::nullopt;
            }
            return context.addBlock(joinLabel);
        }

        const std::string joinLabel = context.blockName("if_join");
        appendInst(context, currentBlockIndex, MirBranchInst{condition, thenLabel, joinLabel});
        lowerBlock(sema, ownership, ifStmt->thenBlock.get(), thenLabel, context, joinLabel, emitter);
        return context.addBlock(joinLabel);
    }

    if (auto* loop = dynamic_cast<const LoopStmt*>(stmt)) {
        const std::string headerLabel = context.blockName("loop_header");
        const std::string bodyLabel = context.blockName("loop_body");
        const std::string exitLabel = context.blockName("loop_exit");
        appendInst(context, currentBlockIndex, MirGotoInst{headerLabel});
        size_t headerIndex = context.addBlock(headerLabel);
        if (loop->condition) {
            const MirValue condition = lowerExpr(sema, loop->condition.get(), context, headerIndex);
            if (condition.terminates) {
                return std::nullopt;
            }
            appendInst(context, headerIndex, MirBranchInst{condition, bodyLabel, exitLabel});
        } else {
            appendInst(context, headerIndex, MirGotoInst{bodyLabel});
        }
        context.loopStack.push_back(LoopTargets{headerLabel, exitLabel});
        lowerBlock(sema, ownership, loop->body.get(), bodyLabel, context, headerLabel, emitter);
        context.loopStack.pop_back();
        return context.addBlock(exitLabel);
    }

    if (auto* scan = dynamic_cast<const ScanStmt*>(stmt)) {
        const MirValue iterable = lowerExpr(sema, scan->iterable.get(), context, currentBlockIndex);
        if (iterable.terminates) {
            return std::nullopt;
        }
        const auto* scanIterableType = sema.lookupExprType(scan->iterable.get());
        // Set/Map/Queue scans hand out `ref` items/entries just
        // like Vec/Array/Span, so the owner is borrowed for the
        // whole body: mutation or move of the owner mid-scan
        // conflicts with this borrow in the MIR gate too.
        const bool scanBorrowsIterable = scanIterableType &&
            (scanIterableType->name == "Vec" ||
             scanIterableType->name == "Array" ||
             scanIterableType->name == "Span" ||
             scanIterableType->name == "Str" ||
             scanIterableType->name == "Set" ||
             scanIterableType->name == "Map" ||
             scanIterableType->name == "Queue");
        // Root owner behind an inline view iterable, so the scan
        // borrow provenance reaches the binding it actually holds.
        std::string iterableRootKey;
        std::string iterableRootName;
        std::string iterablePath;
        if (iterable.bindingKey.empty()) {
            std::vector<std::string> pathSegments;
            const std::function<const IdentExpr*(const Expr*)> rootIdent =
                [&](const Expr* expr) -> const IdentExpr* {
                if (const auto* ident =
                        dynamic_cast<const IdentExpr*>(expr)) {
                    return ident;
                }
                if (const auto* member =
                        dynamic_cast<const MemberExpr*>(expr)) {
                    const IdentExpr* root = rootIdent(member->object.get());
                    if (root) {
                        pathSegments.push_back(member->member);
                    }
                    return root;
                }
                if (const auto* index =
                        dynamic_cast<const IndexExpr*>(expr)) {
                    const IdentExpr* root = rootIdent(index->object.get());
                    if (root) {
                        pathSegments.push_back("*");
                    }
                    return root;
                }
                if (const auto* borrow =
                        dynamic_cast<const BorrowExpr*>(expr)) {
                    return rootIdent(borrow->target.get());
                }
                if (const auto* call =
                        dynamic_cast<const CallExpr*>(expr)) {
                    if (const auto* member =
                            dynamic_cast<const MemberExpr*>(
                                call->callee.get())) {
                        // Inline view method (as_str/span/get):
                        // the borrow holds the receiver place,
                        // whose own path the recursion records.
                        return rootIdent(member->object.get());
                    }
                }
                return nullptr;
            };
            if (const IdentExpr* root = rootIdent(scan->iterable.get());
                root) {
                // An ordinary fn parameter root carries no backend
                // binding key (its identity is the name); stamp
                // the "$place.<name>" identity the MIR borrow
                // check maps keyless parameter events to, so a
                // scan over a parameter iterable is tracked
                // instead of counted untracked.
                iterableRootKey = root->backendBindingKey.empty()
                    ? "$place." + root->name
                    : root->backendBindingKey;
                iterableRootName = root->name;
                for (const std::string& segment : pathSegments) {
                    if (!iterablePath.empty()) {
                        iterablePath += ".";
                    }
                    iterablePath += segment;
                }
            }
        }
        const auto itemTypeIt = sema.result().scanItemTypes.find(scan);
        const std::string itemType = itemTypeIt != sema.result().scanItemTypes.end()
            ? itemTypeIt->second.describeQualified()
            : std::string("<unknown>");
        const std::string headerLabel = context.blockName("scan_header");
        const std::string bodyLabel = context.blockName("scan_body");
        const std::string exitLabel = context.blockName("scan_exit");
        // Every scan resets its iterator state on entry, so a scan inside
        // a loop or nested scan re-runs from the first item each time it
        // is reached instead of only on the first pass.
        appendInst(
            context,
            currentBlockIndex,
            MirScanInitInst{
                headerLabel + "::" + scan->itemName,
                scan->itemName,
                scan->indexName,
                itemType,
                iterable,
                scan->itemBindingKey,
                scan->indexBindingKey,
                scanBorrowsIterable,
                iterableRootKey,
                iterableRootName,
                iterablePath});
        appendInst(context, currentBlockIndex, MirGotoInst{headerLabel});
        const size_t headerIndex = context.addBlock(headerLabel);
        appendInst(
            context,
            headerIndex,
            MirScanInst{
                scan->itemName,
                scan->indexName,
                itemType,
                iterable,
                bodyLabel,
                exitLabel,
                scan->itemBindingKey,
                scan->indexBindingKey,
                scanBorrowsIterable,
                iterableRootKey,
                iterableRootName,
                iterablePath,
                scanIterableLiteralMustEnter(scan->iterable.get())});
        // Temporary owners behind the iterable (a view of a
        // temporary, or an owned temporary iterable itself) live
        // for the whole scan and drop at exit/unwind, never leak.
        std::vector<MirTemporaryDrop> scanDrops = iterable.borrowedOwners;
        const auto* iterableType = sema.lookupExprType(scan->iterable.get());
        if (iterableType && iterableType->isOwned() && !iterable.projectionBorrow &&
            !sema.isPlaceExpression(scan->iterable.get())) {
            appendUniqueTemporaryDrop(
                scanDrops,
                MirTemporaryDrop{iterable.text, iterableType->describeQualified(), iterable.bindingKey});
        }
        context.loopStack.push_back(LoopTargets{headerLabel, exitLabel});
        context.scanTemporaryDrops.push_back(scanDrops);
        lowerBlock(sema, ownership, scan->body.get(), bodyLabel, context, headerLabel, emitter);
        context.scanTemporaryDrops.pop_back();
        context.loopStack.pop_back();
        const size_t exitIndex = context.addBlock(exitLabel);
        appendTemporaryDrops(context, exitIndex, scanDrops);
        return exitIndex;
    }

    if (auto* scope = dynamic_cast<const ScopeStmt*>(stmt)) {
        const std::string scopeLabel = context.blockName("scope_" + scope->name);
        const std::string contLabel = context.blockName("scope_cont");
        appendInst(context, currentBlockIndex, MirGotoInst{scopeLabel});
        lowerBlock(sema, ownership, scope->body.get(), scopeLabel, context, contLabel, emitter);
        return context.addBlock(contLabel);
    }

    if (auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
        if (pick->branches.empty()) {
            // Sema requires at least one branch (exhaustiveness);
            // an empty pick must not lower to a switch with no
            // cases or vanish as a silent terminator.
            throwMirInternal(pick->span, "empty pick");
        }
        const MirValue value = lowerExpr(sema, pick->value.get(), context, currentBlockIndex);
        if (value.terminates) {
            return std::nullopt;
        }
        const auto* pickedType = sema.lookupExprType(pick->value.get());
        // A single irrefutable branch (binding branch rewritten by sema
        // to `_` + `val y = x`, or a lone wildcard) always runs: lower
        // it as a plain block, never as a switch over a non-choice.
        if (pick->branches.size() == 1 && pick->branches.front().tag == "_" &&
            !pick->branches.front().tuplePattern) {
            const auto& branch = pick->branches.front();
            const bool needsJoin = !emitter.blockDefinitelyTerminates(branch.body.get());
            const std::string branchLabel = context.blockName("pick_irrefutable");
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            if (branch.pattern && branch.pattern->kind == PickPatternKind::Wildcard &&
                pickedType && !pickedType->isView() &&
                sema.lookupChoiceForType(*pickedType) != nullptr &&
                pickTypeContainsOwned(sema, *pickedType)) {
                // Owned scrutinee only: a borrowed scrutinee's
                // payload still belongs to its owner, so the
                // wildcard drops nothing.
                appendDropForValue(
                    context, currentBlockIndex, value.text, *pickedType, value.bindingKey);
            }
            appendInst(context, currentBlockIndex, MirGotoInst{branchLabel});
            lowerBlock(
                sema,
                ownership,
                branch.body.get(),
                branchLabel,
                context,
                needsJoin ? joinLabel : std::string{},
                emitter);
            if (!needsJoin) {
                return std::nullopt;
            }
            return context.addBlock(joinLabel);
        }
        const bool needsDecisionTree = pickedType && std::any_of(
            pick->branches.begin(), pick->branches.end(),
            [&](const PickBranch& branch) {
                return pickPatternHasNested(branch.pattern.get()) ||
                    (branch.pattern && branch.pattern->kind == PickPatternKind::Wildcard &&
                     !pickedType->isView() &&
                     pickTypeContainsOwned(sema, *pickedType));
            });
        if (needsDecisionTree) {
            const bool needsJoin = std::any_of(
                pick->branches.begin(), pick->branches.end(),
                [&](const PickBranch& branch) {
                    return !emitter.blockDefinitelyTerminates(branch.body.get());
                });
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            lowerPickDecisionTree(
                sema, context, currentBlockIndex, value, *pickedType, pick->branches,
                [&](const BlockStmt* body, const std::string& label) {
                    lowerBlock(
                        sema, ownership, body, label, context,
                        needsJoin ? joinLabel : std::string{}, emitter);
                    return !emitter.blockDefinitelyTerminates(body);
                });
            if (!needsJoin) {
                return std::nullopt;
            }
            return context.addBlock(joinLabel);
        }
        if (pickedType && pickedType->name == "Tuple") {
            const auto& branch = pick->branches.front();
            if (branch.tuplePattern) {
                lowerTuplePickPattern(branch.tuplePattern, value, *pickedType, context, currentBlockIndex);
            }

            const bool needsJoin = !emitter.blockDefinitelyTerminates(branch.body.get());
            const std::string branchLabel = context.blockName("pick_tuple");
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            appendInst(context, currentBlockIndex, MirGotoInst{branchLabel});
            lowerBlock(
                sema,
                ownership,
                branch.body.get(),
                branchLabel,
                context,
                needsJoin ? joinLabel : std::string{},
                emitter);
            if (!needsJoin) {
                return std::nullopt;
            }
            return context.addBlock(joinLabel);
        }

        const bool needsJoin = [&]() {
            for (const auto& branch : pick->branches) {
                if (!emitter.blockDefinitelyTerminates(branch.body.get())) {
                    return true;
                }
            }
            return false;
        }();
        const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
        std::vector<MirPickCase> cases;
        cases.reserve(pick->branches.size());
        for (size_t branchIndex = 0; branchIndex < pick->branches.size(); ++branchIndex) {
            const auto& branch = pick->branches[branchIndex];
            auto [bindings, bindingKeys] = flatPickCaseBindings(branch);
            MirPickCase pickCase{
                branch.tag, std::move(bindings), context.blockName("pick_" + branch.tag),
                std::move(bindingKeys)};
            pickCase.bindingPlaceKinds =
                flatPickCaseBindingKinds(sema, pickedType, branch);
            pickCase.bindingBorrowed =
                flatPickCaseBindingBorrowed(sema, pickedType, branch);
            pickCase.consumesScrutinee = !pickedType ||
                pickBranchConsumesScrutinee(
                    sema, *pickedType, pick->branches, branchIndex);
            cases.push_back(std::move(pickCase));
        }
        MirPickInst pickInst{value, cases};
        pickInst.consumesScrutinee = pickedType &&
            pickConsumesScrutinee(sema, *pickedType, pick->branches);
        appendInst(context, currentBlockIndex, std::move(pickInst));
        for (size_t i = 0; i < pick->branches.size(); ++i) {
            lowerBlock(
                sema,
                ownership,
                pick->branches[i].body.get(),
                cases[i].targetLabel,
                context,
                needsJoin ? joinLabel : std::string{},
                emitter);
        }
        if (!needsJoin) {
            return std::nullopt;
        }
        return context.addBlock(joinLabel);
    }

    if (auto* tryStmt = dynamic_cast<const TryStmt*>(stmt)) {
        const MirValue value = lowerExpr(sema, tryStmt->expr.get(), context, currentBlockIndex);
        if (value.terminates) {
            return std::nullopt;
        }
        if (tryStmt->autoPropagate) {
            // Use the ordinary failure CFG so the implicit return performs the
            // same ownership cleanup as an explicit `else error { return Fail(error) }`.
            const std::string failLabel = context.blockName("try_fail");
            const std::string failName = context.tempName();
            MirTryInst tryInst{
                value, tryStmt->name, failName, failLabel, false, tryStmt->backendBindingKey, {}, true};
            if (const auto* outcome = sema.lookupExprType(tryStmt->expr.get());
                outcome && outcome->params.size() == 2) {
                tryInst.okPlaceKind = mirPlaceKind(&outcome->params[0]);
                tryInst.failPlaceKind = mirPlaceKind(&outcome->params[1]);
            }
            appendInst(context, currentBlockIndex, std::move(tryInst));
            const size_t failIndex = context.addBlock(failLabel);
            const auto* outcomeType = sema.lookupExprType(tryStmt->expr.get());
            const std::string failType = outcomeType->params[1].describeQualified();
            const std::string result = context.tempName();
            appendInst(context, failIndex, MirChoiceMakeInst{
                result, context.function.returnType, "Fail", {MirValue{failName, failType, false}}});
            appendDropInsts(context, failIndex, dropsBeforeStmt(ownership, stmt));
            for (auto it = context.scanTemporaryDrops.rbegin();
                 it != context.scanTemporaryDrops.rend(); ++it) {
                appendTemporaryDrops(context, failIndex, *it);
            }
            appendInst(context, failIndex, MirReturnInst{MirValue{result, context.function.returnType, false}});
            return currentBlockIndex;
        }

        const std::string failLabel = context.blockName("try_fail");
        MirTryInst tryInst{
            value, tryStmt->name, tryStmt->failName, failLabel, false, tryStmt->backendBindingKey, tryStmt->failBindingKey, true};
        if (const auto* outcome = sema.lookupExprType(tryStmt->expr.get());
            outcome && outcome->params.size() == 2) {
            tryInst.okPlaceKind = mirPlaceKind(&outcome->params[0]);
            tryInst.failPlaceKind = mirPlaceKind(&outcome->params[1]);
        }
        appendInst(context, currentBlockIndex, std::move(tryInst));
        lowerBlock(sema, ownership, tryStmt->failBlock.get(), failLabel, context, {}, emitter);
        return currentBlockIndex;
    }

    if (auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
        const std::string rawLabel = context.blockName("raw");
        const std::string contLabel = context.blockName("raw_cont");
        const std::string rawRegion = context.rawRegionName();
        appendInst(context, currentBlockIndex, MirGotoInst{rawLabel});
        context.rawRegionStack.push_back(rawRegion);
        lowerBlock(sema, ownership, raw->body.get(), rawLabel, context, contLabel, emitter);
        context.rawRegionStack.pop_back();
        return context.addBlock(contLabel);
    }

    if (dynamic_cast<const StopStmt*>(stmt)) {
        const auto* loop = context.currentLoop();
        if (!loop) {
            // Sema rejects `stop` outside a loop (CAT0112); an
            // empty target label here is a lowering gap.
            throwMirInternal(stmt->span, "stop with no enclosing loop");
        }
        appendDropInsts(context, currentBlockIndex, dropsBeforeStmt(ownership, stmt));
        appendInst(context, currentBlockIndex, MirStopInst{loop->breakLabel});
        return std::nullopt;
    }

    if (dynamic_cast<const SkipStmt*>(stmt)) {
        const auto* loop = context.currentLoop();
        if (!loop) {
            throwMirInternal(stmt->span, "skip with no enclosing loop");
        }
        appendDropInsts(context, currentBlockIndex, dropsBeforeStmt(ownership, stmt));
        appendInst(context, currentBlockIndex, MirSkipInst{loop->continueLabel});
        return std::nullopt;
    }

    // Dispatch above is exhaustive over the statement kinds sema
    // accepts. Reaching here means a node kind was added without
    // its MIR lowering; fail loudly instead of silently dropping
    // the statement from the program.
    throwMirInternal(stmt ? stmt->span : SourceSpan{}, "statement");
}

} // namespace mir_detail

} // namespace claw::frontend
