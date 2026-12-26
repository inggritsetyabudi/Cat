#include "claw_ir/mir/mir_internal.h"


#include <algorithm>
#include <limits>
#include <utility>

namespace claw::frontend {

using namespace mir_detail;

namespace mir_detail {

// Lowers a borrowed projection place (`local.db.port`,
// `values[0]`) to explicit place-address instructions. The
// ordinary field/index lowering loads a copy, so a borrow of
// that copy would write through to a spill instead of the
// owner, and a borrow stored into a carrier payload
// (`Ok(ref self.value)`) would point at the dead spill. The
// object may also be a view value itself
// (`arena.get_mut(id).items`), whose address identity already
// names the owner slot. Returns nullopt for non-places, which
// keep the existing lowering.
std::optional<MirValue> lowerBorrowPlace(
    const SemanticAnalyzer& sema,
    const Expr* expr,
    const std::string& viewType,
    FunctionLoweringContext& context,
    size_t& blockIndex,
    bool mutableBorrow) {
    const auto lowerObject = [&](const Expr* objectExpr) -> std::optional<MirValue> {
        if (dynamic_cast<const IdentExpr*>(objectExpr)) {
            return lowerExpr(sema, objectExpr, context, blockIndex);
        }
        if (dynamic_cast<const MemberExpr*>(objectExpr) ||
            dynamic_cast<const IndexExpr*>(objectExpr)) {
            const std::string objectType = exprType(sema, objectExpr);
            const std::string prefix = mutableBorrow ? "ref mut " : "ref ";
            const std::string objectViewType =
                objectType.rfind("ref mut ", 0) == 0 ||
                        objectType.rfind("ref ", 0) == 0
                    ? objectType
                    : prefix + objectType;
            return lowerBorrowPlace(
                sema, objectExpr, objectViewType, context, blockIndex,
                mutableBorrow);
        }
        const ResolvedType* objectType = sema.lookupExprType(objectExpr);
        if (objectType && objectType->isView() &&
            (!mutableBorrow || objectType->viewKind == "ref mut")) {
            return lowerExpr(sema, objectExpr, context, blockIndex);
        }
        // A Span value names the owner's buffer directly, so a
        // shared element borrow through a temporary span
        // (`ref self.values.span()[1]`) is the owner's element
        // address, not a copy's.
        if (objectType && !mutableBorrow && objectType->name == "Span" &&
            !objectType->isView()) {
            return lowerExpr(sema, objectExpr, context, blockIndex);
        }
        return std::nullopt;
    };
    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        std::optional<MirValue> object = lowerObject(member->object.get());
        if (!object.has_value() || object->terminates) {
            return object;
        }
        const std::string result = context.tempName();
        appendInst(context, blockIndex, MirFieldInst{
            result, *object, member->member, viewType, true});
        MirValue placeValue{result, viewType, false};
        placeValue.placeKind =
            mutableBorrow ? MirPlaceKind::RefMut : MirPlaceKind::Ref;
        placeValue.useKind =
            mutableBorrow ? MirUseKind::BorrowMut : MirUseKind::Borrow;
        placeValue.borrowRootKey = object->bindingKey.empty()
            ? object->borrowRootKey
            : object->bindingKey;
        placeValue.borrowRootName = object->bindingKey.empty()
            ? object->borrowRootName
            : object->text;
        placeValue.borrowRootKind = object->bindingKey.empty()
            ? object->borrowRootKind
            : object->placeKind;
        placeValue.borrowPath = object->borrowPath.empty()
            ? member->member
            : object->borrowPath + "." + member->member;
        return placeValue;
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        std::optional<MirValue> object = lowerObject(index->object.get());
        if (!object.has_value() || object->terminates) {
            return object;
        }
        MirValue indexValue;
        const auto savedIndex =
            context.savedPlaceIndexes.find(index->index.get());
        if (savedIndex != context.savedPlaceIndexes.end()) {
            indexValue = savedIndex->second;
        } else {
            indexValue = lowerExpr(sema, index->index.get(), context, blockIndex);
            if (context.savingPlaceIndexes && !indexValue.terminates) {
                context.savedPlaceIndexes.emplace(
                    index->index.get(), indexValue);
            }
        }
        if (indexValue.terminates) {
            return indexValue;
        }
        const std::string result = context.tempName();
        appendInst(context, blockIndex, MirIndexInst{
            result, *object, indexValue, viewType, true});
        MirValue placeValue{result, viewType, false};
        placeValue.placeKind =
            mutableBorrow ? MirPlaceKind::RefMut : MirPlaceKind::Ref;
        placeValue.useKind =
            mutableBorrow ? MirUseKind::BorrowMut : MirUseKind::Borrow;
        placeValue.borrowRootKey = object->bindingKey.empty()
            ? object->borrowRootKey
            : object->bindingKey;
        placeValue.borrowRootName = object->bindingKey.empty()
            ? object->borrowRootName
            : object->text;
        placeValue.borrowRootKind = object->bindingKey.empty()
            ? object->borrowRootKind
            : object->placeKind;
        placeValue.borrowPath = object->borrowPath.empty()
            ? std::string("*")
            : object->borrowPath + ".*";
        return placeValue;
    }
    return std::nullopt;
}

MirValue lowerExpr(
    const SemanticAnalyzer& sema,
    const Expr* expr,
    FunctionLoweringContext& context,
    size_t& blockIndex) {
    const SpanGuard spanGuard(context, expr ? expr->span : SourceSpan{});
    if (!expr) {
        return MirValue{"unit", "Unit", true};
    }

    if (auto* value = dynamic_cast<const IntExpr*>(expr)) {
        return MirValue{value->value, exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const CharExpr*>(expr)) {
        return MirValue{std::to_string(value->value), exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const FloatExpr*>(expr)) {
        return MirValue{value->value, exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const StringExpr*>(expr)) {
        return MirValue{quoted(value->value), exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const BoolExpr*>(expr)) {
        return MirValue{value->value ? "true" : "false", exprType(sema, expr), false};
    }
    if (auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        if (tuple->elements.empty()) {
            return MirValue{"unit", "Unit", true};
        }
        const std::string type = exprType(sema, expr);
        const std::string result = context.tempName();
        appendInst(context, blockIndex, MirBindingInst{false, result, type, std::nullopt});
        const MirValue object{result, type, false};
        for (size_t i = 0; i < tuple->elements.size(); ++i) {
            const MirValue element = lowerExpr(sema, tuple->elements[i].get(), context, blockIndex);
            if (element.terminates) {
                return element;
            }
            if (element.isUnit || element.type == "Unit") {
                continue;
            }
            MirStoreFieldInst storeField{object, std::to_string(i), element};
            if (const ResolvedType* tupleType = sema.lookupExprType(expr);
                tupleType && i < tupleType->params.size()) {
                storeField.plainCopyOut =
                    sema.isPlainCopyType(tupleType->params[i]);
            }
            appendInst(context, blockIndex, std::move(storeField));
        }
        return object;
    }
    if (auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        const std::string type = exprType(sema, expr);
        if (array->isVec || array->isSet || array->isMap) {
            // Owned collection literal: elements (for a map,
            // flattened key/value pairs) are evaluated left to
            // right and move into the collection. Set/Map keep
            // insertion order; a duplicate set element keeps the
            // first and drops the incoming value once, a
            // duplicate map key replaces the value at its first
            // position and drops the incoming key once -- that
            // dedup is the backend's storage job, tracked here
            // by the exact Set.literal / Map.literal tag.
            const std::string tag = array->isVec ? "Vec.literal"
                : array->isSet ? "Set.literal"
                               : "Map.literal";
            std::vector<MirValue> elements;
            elements.reserve(array->elements.size());
            for (const auto& elementExpr : array->elements) {
                MirValue element = lowerExpr(sema, elementExpr.get(), context, blockIndex);
                if (element.terminates) {
                    return element;
                }
                elements.push_back(std::move(element));
            }
            const std::string result = context.tempName();
            MirCallInst literal{
                result,
                tag,
                std::move(elements),
                type,
                std::optional<std::string>{tag},
                std::nullopt,
                std::nullopt,
                std::string{}};
            // Elements move into the collection (plain elements
            // copy).
            literal.argParamKinds.assign(
                literal.args.size(), MirPlaceKind::Owned);
            appendInst(context, blockIndex, std::move(literal));
            return MirValue{result, type, false};
        }
        const std::string result = context.tempName();
        appendInst(context, blockIndex, MirBindingInst{false, result, type, std::nullopt});
        const MirValue object{result, type, false};
        for (size_t i = 0; i < array->elements.size(); ++i) {
            const MirValue element = lowerExpr(sema, array->elements[i].get(), context, blockIndex);
            if (element.terminates) {
                return element;
            }
            MirStoreFieldInst storeField{object, std::to_string(i), element};
            if (const ResolvedType* arrayType = sema.lookupExprType(expr);
                arrayType && !arrayType->params.empty()) {
                storeField.plainCopyOut =
                    sema.isPlainCopyType(arrayType->params.front());
            }
            appendInst(context, blockIndex, std::move(storeField));
        }
        return object;
    }
    if (auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        const MirValue condition = lowerExpr(sema, ifExpr->condition.get(), context, blockIndex);
        if (condition.terminates) {
            return condition;
        }
        const std::string type = exprType(sema, expr);
        const bool hasResult = type != "Unit" && type != "Never" && type != "<unknown>";
        const std::string result = hasResult ? context.tempName() : std::string{};
        if (hasResult) {
            appendInst(context, blockIndex, MirBindingInst{true, result, type, std::nullopt});
        }

        const std::string thenLabel = context.blockName("if_then");
        const std::string elseLabel = ifExpr->elseBlock ? context.blockName("if_else") : std::string{};
        const bool thenTerminates = context.emitter->blockDefinitelyTerminates(ifExpr->thenBlock.get());
        const bool elseTerminates = ifExpr->elseBlock && context.emitter->blockDefinitelyTerminates(ifExpr->elseBlock.get());
        const bool needsJoin = !ifExpr->elseBlock || !thenTerminates || !elseTerminates;
        const std::string joinLabel = needsJoin ? context.blockName("if_join") : std::string{};
        appendInst(context, blockIndex, MirBranchInst{
            condition,
            thenLabel,
            ifExpr->elseBlock ? elseLabel : joinLabel});

        const bool thenContinues = lowerValueBlock(
            sema, context.ownership, ifExpr->thenBlock.get(), thenLabel, needsJoin ? joinLabel : std::string{},
            result, hasResult, context, *context.emitter);
        bool elseContinues = !ifExpr->elseBlock;
        if (ifExpr->elseBlock) {
            elseContinues = lowerValueBlock(
                sema, context.ownership, ifExpr->elseBlock.get(), elseLabel, needsJoin ? joinLabel : std::string{},
                result, hasResult, context, *context.emitter);
        }

        if (!thenContinues && !elseContinues) {
            return MirValue{"unit", type, true, true};
        }
        blockIndex = context.addBlock(joinLabel);
        MirValue resultValue{result, type, false};
        stampBorrowPlaceKind(resultValue, sema.lookupExprType(expr));
        return hasResult ? resultValue : MirValue{"unit", "Unit", true};
    }
    if (auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
        if (pickExpr->branches.empty()) {
            throwMirInternal(pickExpr->span, "empty pick");
        }
        const MirValue value = lowerExpr(sema, pickExpr->value.get(), context, blockIndex);
        if (value.terminates) {
            return value;
        }
        const std::string type = exprType(sema, expr);
        const bool hasResult = type != "Unit" && type != "Never" && type != "<unknown>";
        const std::string result = hasResult ? context.tempName() : std::string{};
        if (hasResult) {
            appendInst(context, blockIndex, MirBindingInst{true, result, type, std::nullopt});
        }

        const auto* pickedType = sema.lookupExprType(pickExpr->value.get());
        // Single irrefutable branch: plain block, never a switch over
        // a non-choice (mirrors the statement form).
        if (pickExpr->branches.size() == 1 &&
            pickExpr->branches.front().tag == "_" &&
            !pickExpr->branches.front().tuplePattern) {
            const auto& branch = pickExpr->branches.front();
            const bool needsJoin =
                !context.emitter->blockDefinitelyTerminates(branch.body.get());
            const std::string branchLabel = context.blockName("pick_irrefutable");
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            if (branch.pattern && branch.pattern->kind == PickPatternKind::Wildcard &&
                pickedType && !pickedType->isView() &&
                sema.lookupChoiceForType(*pickedType) != nullptr &&
                pickTypeContainsOwned(sema, *pickedType)) {
                // The catch-all discards an owned scrutinee; ownership
                // consumed it, so drop it here exactly once. A
                // borrowed scrutinee drops nothing: its owner
                // still holds the payload.
                appendDropForValue(context, blockIndex, value.text, *pickedType, value.bindingKey);
            }
            appendInst(context, blockIndex, MirGotoInst{branchLabel});
            const bool branchContinues = lowerValueBlock(
                sema,
                context.ownership,
                branch.body.get(),
                branchLabel,
                needsJoin ? joinLabel : std::string{},
                result,
                hasResult,
                context,
                *context.emitter);
            if (!branchContinues) {
                return MirValue{"unit", type, true, true};
            }
            blockIndex = context.addBlock(joinLabel);
            MirValue resultValue{result, type, false};
            stampBorrowPlaceKind(resultValue, sema.lookupExprType(expr));
            return hasResult ? resultValue : MirValue{"unit", "Unit", true};
        }
        const bool needsDecisionTree = pickedType && std::any_of(
            pickExpr->branches.begin(), pickExpr->branches.end(),
            [&](const PickBranch& branch) {
                return pickPatternHasNested(branch.pattern.get()) ||
                    (branch.pattern && branch.pattern->kind == PickPatternKind::Wildcard &&
                     !pickedType->isView() &&
                     pickTypeContainsOwned(sema, *pickedType));
            });
        if (needsDecisionTree) {
            const bool needsJoin = std::any_of(
                pickExpr->branches.begin(), pickExpr->branches.end(),
                [&](const PickBranch& branch) {
                    return !context.emitter->blockDefinitelyTerminates(branch.body.get());
                });
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            const bool anyBranchContinues = lowerPickDecisionTree(
                sema, context, blockIndex, value, *pickedType, pickExpr->branches,
                [&](const BlockStmt* body, const std::string& label) {
                    return lowerValueBlock(
                        sema, context.ownership, body, label,
                        needsJoin ? joinLabel : std::string{}, result, hasResult, context,
                        *context.emitter);
                });
            if (!anyBranchContinues) {
                return MirValue{"unit", type, true, true};
            }
            blockIndex = context.addBlock(joinLabel);
            MirValue resultValue{result, type, false};
            stampBorrowPlaceKind(resultValue, sema.lookupExprType(expr));
            return hasResult ? resultValue : MirValue{"unit", "Unit", true};
        }
        if (pickedType && pickedType->name == "Tuple") {
            const auto& branch = pickExpr->branches.front();
            if (branch.tuplePattern) {
                lowerTuplePickPattern(branch.tuplePattern, value, *pickedType, context, blockIndex);
            }

            const bool needsJoin = !context.emitter->blockDefinitelyTerminates(branch.body.get());
            const std::string branchLabel = context.blockName("pick_tuple");
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            appendInst(context, blockIndex, MirGotoInst{branchLabel});
            const bool branchContinues = lowerValueBlock(
                sema,
                context.ownership,
                branch.body.get(),
                branchLabel,
                needsJoin ? joinLabel : std::string{},
                result,
                hasResult,
                context,
                *context.emitter);
            if (!branchContinues) {
                return MirValue{"unit", type, true, true};
            }
            blockIndex = context.addBlock(joinLabel);
            MirValue resultValue{result, type, false};
            stampBorrowPlaceKind(resultValue, sema.lookupExprType(expr));
            return hasResult ? resultValue : MirValue{"unit", "Unit", true};
        }

        const bool needsJoin = std::any_of(pickExpr->branches.begin(), pickExpr->branches.end(), [&](const PickBranch& branch) {
            return !context.emitter->blockDefinitelyTerminates(branch.body.get());
        });
        const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
        std::vector<MirPickCase> cases;
        cases.reserve(pickExpr->branches.size());
        for (size_t branchIndex = 0; branchIndex < pickExpr->branches.size(); ++branchIndex) {
            const auto& branch = pickExpr->branches[branchIndex];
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
                    sema, *pickedType, pickExpr->branches, branchIndex);
            cases.push_back(std::move(pickCase));
        }
        MirPickInst pickInst{value, cases};
        pickInst.consumesScrutinee = pickedType &&
            pickConsumesScrutinee(sema, *pickedType, pickExpr->branches);
        appendInst(context, blockIndex, std::move(pickInst));
        bool anyBranchContinues = false;
        for (size_t i = 0; i < pickExpr->branches.size(); ++i) {
            anyBranchContinues = lowerValueBlock(
                sema, context.ownership, pickExpr->branches[i].body.get(), cases[i].targetLabel,
                needsJoin ? joinLabel : std::string{}, result, hasResult, context, *context.emitter) || anyBranchContinues;
        }

        if (!anyBranchContinues) {
            return MirValue{"unit", type, true, true};
        }
        blockIndex = context.addBlock(joinLabel);
        MirValue resultValue{result, type, false};
        stampBorrowPlaceKind(resultValue, sema.lookupExprType(expr));
        return hasResult ? resultValue : MirValue{"unit", "Unit", true};
    }
    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        if (const auto ctorIt = sema.result().choiceConstructors.find(ident);
            ctorIt != sema.result().choiceConstructors.end()) {
            const std::string result = context.tempName();
            MirChoiceMakeInst choice{
                result,
                ctorIt->second.resultType.describeQualified(),
                ctorIt->second.variantName,
                {}};
            choice.borrowCarrierResult =
                typeCarriesBorrow(ctorIt->second.resultType);
            appendInst(context, blockIndex, std::move(choice));
            MirValue resultValue{result, exprType(sema, expr), false};
            stampBorrowPlaceKind(
                resultValue, &ctorIt->second.resultType);
            return resultValue;
        }
        MirValue identValue{ident->name, exprType(sema, expr), false, false,
                            ident->backendBindingKey};
        identValue.placeKind = mirPlaceKind(sema.lookupExprType(expr));
        // A consuming use of this identifier moves the value out;
        // ownership recorded the drop-flag clear at exactly this
        // expression.
        appendDropFlagClears(context, blockIndex, expr);
        return identValue;
    }
    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        const MirValue object = lowerExpr(sema, member->object.get(), context, blockIndex);
        if (object.terminates) {
            return object;
        }
        const std::string type = exprType(sema, expr);
        const ResolvedType* resultResolvedType = sema.lookupExprType(expr);
        const ResolvedType* objectResolvedType = sema.lookupExprType(member->object.get());
        std::vector<MirTemporaryDrop> borrowedOwners = object.borrowedOwners;
        if (objectResolvedType && objectResolvedType->name != "Arena" && objectResolvedType->name != "Pool" &&
            hasOwnedTupleField(*objectResolvedType) && !object.projectionBorrow &&
            !sema.isPlaceExpression(member->object.get())) {
            appendUniqueTemporaryDrop(
                borrowedOwners,
                MirTemporaryDrop{object.text, objectResolvedType->describeQualified(), object.bindingKey});
        }
        if (type == "Unit") {
            appendTemporaryDrops(context, blockIndex, borrowedOwners);
            return MirValue{"unit", "Unit", true};
        }
        const std::string result = context.tempName();
        MirFieldInst field{result, object, member->member, type};
        field.borrowResult = resultResolvedType &&
            typeMayCarryProvenance(*resultResolvedType);
        appendInst(context, blockIndex, std::move(field));
        if (resultResolvedType &&
            (hasBorrowedStorage(*resultResolvedType) ||
             hasOwnedTupleField(*resultResolvedType))) {
            // An owned field projection borrows the owner's
            // storage: defer temporary-owner drops to the
            // projection's last use instead of dropping the owner
            // here and the shallow field copy again later.
            MirValue resultValue{result, type, false};
            resultValue.borrowedOwners = std::move(borrowedOwners);
            resultValue.projectionBorrow =
                hasOwnedTupleField(*resultResolvedType);
            stampBorrowRoot(resultValue, object, member->member);
            stampBorrowPlaceKind(resultValue, resultResolvedType);
            return resultValue;
        }
        appendTemporaryDrops(context, blockIndex, borrowedOwners);
        MirValue resultValue{result, type, false};
        stampBorrowRoot(resultValue, object, member->member);
        stampBorrowPlaceKind(resultValue, resultResolvedType);
        return resultValue;
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        const MirValue object = lowerExpr(sema, index->object.get(), context, blockIndex);
        if (object.terminates) {
            return object;
        }
        const MirValue indexValue = lowerExpr(sema, index->index.get(), context, blockIndex);
        if (indexValue.terminates) {
            return indexValue;
        }
        const std::string result = context.tempName();
        const std::string type = exprType(sema, expr);
        const ResolvedType* objectResolvedType = sema.lookupExprType(index->object.get());
        const ResolvedType* resultResolvedType = sema.lookupExprType(expr);
        std::vector<MirTemporaryDrop> borrowedOwners = object.borrowedOwners;
        for (const auto& owner : indexValue.borrowedOwners) {
            appendUniqueTemporaryDrop(borrowedOwners, owner);
        }
        if (objectResolvedType && objectResolvedType->name != "Arena" && objectResolvedType->name != "Pool" && hasOwnedTupleField(*objectResolvedType) &&
            !object.projectionBorrow &&
            !sema.isPlaceExpression(index->object.get())) {
            appendUniqueTemporaryDrop(borrowedOwners, MirTemporaryDrop{object.text, objectResolvedType->describeQualified(), object.bindingKey});
        }
        MirIndexInst indexInst{result, object, indexValue, type};
        indexInst.borrowResult = resultResolvedType &&
            typeMayCarryProvenance(*resultResolvedType);
        appendInst(context, blockIndex, std::move(indexInst));
        if (resultResolvedType &&
            (hasBorrowedStorage(*resultResolvedType) ||
             hasOwnedTupleField(*resultResolvedType))) {
            // An owned element projection borrows the owner's
            // storage (indexing does not move out): defer
            // temporary-owner drops to the projection's last use
            // instead of dropping the owner here and the shallow
            // element copy again later.
            MirValue resultValue{result, type, false};
            resultValue.borrowedOwners = std::move(borrowedOwners);
            resultValue.projectionBorrow =
                hasOwnedTupleField(*resultResolvedType);
            stampBorrowRoot(resultValue, object, "*");
            stampBorrowPlaceKind(resultValue, resultResolvedType);
            return resultValue;
        }
        appendTemporaryDrops(context, blockIndex, borrowedOwners);
        MirValue resultValue{result, type, false};
        stampBorrowRoot(resultValue, object, "*");
        stampBorrowPlaceKind(resultValue, resultResolvedType);
        return resultValue;
    }
    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        if (auto place = lowerBorrowPlace(
                sema, borrow->target.get(), exprType(sema, expr), context,
                blockIndex, borrow->isMutable);
            place.has_value()) {
            return *place;
        }
        MirValue lowered = lowerExpr(sema, borrow->target.get(), context, blockIndex);
        lowered.type = exprType(sema, expr);
        // Explicit borrow of the target place: the value still names
        // the owner binding, and useKind records that this operand
        // borrows it instead of moving it.
        lowered.useKind = borrow->isMutable ? MirUseKind::BorrowMut
                                            : MirUseKind::Borrow;
        const ResolvedType* targetType = sema.lookupExprType(borrow->target.get());
        if (targetType && targetType->name != "Arena" && targetType->name != "Pool" && hasOwnedTupleField(*targetType) &&
            !lowered.projectionBorrow &&
            !sema.isPlaceExpression(borrow->target.get())) {
            appendUniqueTemporaryDrop(
                lowered.borrowedOwners,
                MirTemporaryDrop{lowered.text, targetType->describeQualified(), lowered.bindingKey});
        }
        return lowered;
    }
    if (auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
        const MirValue operand = lowerExpr(sema, unary->operand.get(), context, blockIndex);
        if (operand.terminates) {
            return operand;
        }
        const std::string result = context.tempName();
        const std::string type = exprType(sema, expr);
        appendInst(context, blockIndex, MirUnaryInst{
            result, unary->op, operand, type,
            overflowCheckForUnary(unary->op, operand.type, type)});
        appendTemporaryDrops(context, blockIndex, operand.borrowedOwners);
        return MirValue{result, type, false};
    }
    if (auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        auto getOpMethod = [](const std::string& op) -> std::string {
            if (op == "+") return "add";
            if (op == "-") return "sub";
            if (op == "*") return "mul";
            if (op == "/") return "div";
            if (op == "==" || op == "!=") return "equal";
            if (op == "<" || op == ">" || op == "<=" || op == ">=") return "compare";
            return "";
        };

        std::string opMethod = getOpMethod(binary->op);
        // Method registry keys are bare "Type.method"; the qualified
        // IR type spelling must not leak into the lookup, and the
        // signature's receiver identity must match the operand's
        // nominal identity so a same-named shape from another module
        // never inherits this module's operator.
        const ResolvedType* leftResolvedType = sema.lookupExprType(binary->left.get());
        std::string leftTypeName = leftResolvedType ? leftResolvedType->name : std::string{};
        std::string fullMethodName = leftTypeName + "." + opMethod;
        // The signature semantic analysis recorded for this
        // expression wins: it is specialized at the
        // instantiation, and a bound operator on a type
        // parameter (`x + other` with `T: Adder`) has no
        // `Type.method` registry entry at all -- without it
        // the operator fell through to a plain binary
        // instruction with no dispatch and no provenance.
        const FunctionSignature* opSignature =
            opMethod.empty() ? nullptr
                             : sema.lookupOperatorSignature(binary);
        if (!opSignature && !opMethod.empty()) {
            opSignature = sema.lookupFunctionSignature(fullMethodName);
            if (opSignature && leftResolvedType &&
                !leftResolvedType->nominalIdentity.empty() &&
                opSignature->receiverType.has_value() &&
                !opSignature->receiverType->nominalIdentity.empty() &&
                leftResolvedType->nominalIdentity !=
                    opSignature->receiverType->nominalIdentity) {
                opSignature = nullptr;
            }
        }

        if (binary->op == "is") {
            // `value is variant` lowers to the same pick/switch the
            // frontend already validates: the named variant stores
            // true, the catch-all stores false. No payload is bound
            // and the choice value is not consumed.
            const MirValue left = lowerExpr(sema, binary->left.get(), context, blockIndex);
            if (left.terminates) {
                return left;
            }
            const auto* variantIdent =
                dynamic_cast<const IdentExpr*>(binary->right.get());
            const std::string variantName =
                variantIdent ? variantIdent->name : std::string{};
            const std::string result = context.tempName();
            appendInst(context, blockIndex, MirBindingInst{true, result, "Bool", std::nullopt});
            const std::string trueLabel = context.blockName("is_" + variantName);
            const std::string falseLabel = context.blockName("is_other");
            const std::string mergeLabel = context.blockName("is_merge");
            std::vector<MirPickCase> cases;
            cases.push_back(MirPickCase{variantName, {}, trueLabel, {}});
            cases.push_back(MirPickCase{"_", {}, falseLabel, {}});
            appendInst(context, blockIndex, MirPickInst{left, cases});
            const size_t trueIndex = context.addBlock(trueLabel);
            const size_t falseIndex = context.addBlock(falseLabel);
            const size_t mergeIndex = context.addBlock(mergeLabel);
            appendInst(context, trueIndex,
                       MirStoreInst{result, MirValue{"true", "Bool", false}});
            appendInst(context, trueIndex, MirGotoInst{mergeLabel});
            appendInst(context, falseIndex,
                       MirStoreInst{result, MirValue{"false", "Bool", false}});
            appendInst(context, falseIndex, MirGotoInst{mergeLabel});
            blockIndex = mergeIndex;
            return MirValue{result, "Bool", false};
        }

        if (binary->op == "and" || binary->op == "or") {
            const MirValue left = lowerExpr(sema, binary->left.get(), context, blockIndex);
            if (left.terminates) {
                return left;
            }
            const std::string result = context.tempName();
            appendInst(context, blockIndex, MirBindingInst{true, result, "Bool", std::nullopt});

            const std::string rightLabel = context.blockName("logic_rhs");
            const std::string shortLabel = context.blockName("logic_short");
            const std::string mergeLabel = context.blockName("logic_merge");
            const std::string trueLabel = binary->op == "and" ? rightLabel : shortLabel;
            const std::string falseLabel = binary->op == "and" ? shortLabel : rightLabel;
            appendInst(context, blockIndex, MirBranchInst{left, trueLabel, falseLabel});

            const size_t rightIndex = context.addBlock(rightLabel);
            const size_t shortIndex = context.addBlock(shortLabel);
            const size_t mergeIndex = context.addBlock(mergeLabel);
            appendInst(context, shortIndex, MirStoreInst{result, MirValue{binary->op == "or" ? "true" : "false", "Bool", false}});
            appendInst(context, shortIndex, MirGotoInst{mergeLabel});

            size_t rightBlockIndex = rightIndex;
            const MirValue right = lowerExpr(sema, binary->right.get(), context, rightBlockIndex);
            if (!right.terminates) {
                appendInst(context, rightBlockIndex, MirStoreInst{result, right});
                appendInst(context, rightBlockIndex, MirGotoInst{mergeLabel});
            }
            blockIndex = mergeIndex;
            return MirValue{result, "Bool", false};
        }

        if (!opMethod.empty() && opSignature) {
            const MirValue left = lowerExpr(sema, binary->left.get(), context, blockIndex);
            if (left.terminates) {
                return left;
            }
            const MirValue right = lowerExpr(sema, binary->right.get(), context, blockIndex);
            if (right.terminates) {
                return right;
            }
            std::string result = context.tempName();
            const std::string type = exprType(sema, expr);
            const bool negate = binary->op == "!=";
            const bool ordering = opMethod == "compare";
            const std::string callType = ordering ? "Int32" : type;
            // A bound dispatch or a generic implementation
            // lowers exactly like the explicit generic method
            // call: receiver in builtinReceiver, the explicit
            // operand as the one argument, contract stamps
            // for monomorphization to resolve the one
            // admitted implementation after substitution. A
            // concrete implementation is a direct call with
            // both operands as arguments.
            const bool genericDispatch =
                opSignature &&
                ((opSignature->identity.empty() &&
                  !opSignature->contractName.empty()) ||
                 !opSignature->typeParams.empty());
            std::vector<MirValue> args =
                genericDispatch ? std::vector<MirValue>{right}
                                : std::vector<MirValue>{left, right};
            MirCallInst opCall{
                result, fullMethodName, std::move(args), callType,
                genericDispatch
                    ? std::optional<std::string>("Generic.method")
                    : std::nullopt,
                std::nullopt,
                genericDispatch
                    ? std::optional<MirValue>(left)
                    : std::nullopt,
                opSignature ? opSignature->identity : std::string{}};
            if (opSignature) {
                if (genericDispatch) {
                    opCall.contractName = opSignature->contractName;
                    opCall.contractIdentity =
                        opSignature->contractIdentity;
                    opCall.receiverParamKind =
                        opSignature->receiverType.has_value()
                            ? mirPlaceKind(
                                  &*opSignature->receiverType)
                            : MirPlaceKind::Unknown;
                    if (!opSignature->paramTypes.empty()) {
                        opCall.argParamKinds.push_back(mirPlaceKind(
                            &opSignature->paramTypes.front()));
                    }
                } else {
                    opCall.argParamKinds.push_back(
                        opSignature->receiverType.has_value()
                            ? mirPlaceKind(&*opSignature->receiverType)
                            : MirPlaceKind::Unknown);
                    if (!opSignature->paramTypes.empty()) {
                        opCall.argParamKinds.push_back(
                            mirPlaceKind(&opSignature->paramTypes.front()));
                    }
                }
            }
            // An operator is an implicit method call, so a
            // borrow-carrying result (`a + b -> Str/Span/
            // Maybe[Span]/Result[ref T, ArenaError]`) carries
            // the same provenance stamps as the explicit call:
            // the body-proven or derived source operand (0 is
            // the receiver, 1 the argument), a proven static
            // result, or the candidate may-set of both
            // borrow-typed operands when no source is proven.
            // Without any stamp the result was unknown in the
            // MIR gate: mutating the source owner under the
            // result passed `check`, and rebinding a carrier
            // from an operator result kept its previous owner
            // bound forever.
            const ResolvedType* operatorResultType =
                sema.lookupExprType(expr);
            const bool operatorCarriesBorrow =
                operatorResultType &&
                typeCarriesBorrow(*operatorResultType) &&
                !negate && !ordering;
            std::optional<size_t> operatorSource;
            if (operatorCarriesBorrow && opSignature) {
                const bool sourceProven =
                    opSignature->viewReturnSourceProven &&
                    opSignature->hasViewReturnSourceSummary();
                if (sourceProven &&
                    opSignature->viewReturnSources().empty()) {
                    opCall.borrowStaticResult = true;
                } else if (sourceProven) {
                    // The whole proven may-set: both operands,
                    // one, or (above) none. A generic dispatch
                    // names the receiver through
                    // borrowFromReceiver and the explicit
                    // operand as argument 0, like the explicit
                    // generic method call; a direct call names
                    // operand indices into its two arguments.
                    for (const size_t source :
                         opSignature->viewReturnSources()) {
                        if (source >= 2) {
                            continue;
                        }
                        std::vector<std::string> joinedPaths;
                        if (const auto paths =
                                opSignature->viewReturnSourcePaths
                                    .find(source);
                            paths != opSignature
                                         ->viewReturnSourcePaths
                                         .end()) {
                            for (const auto& path : paths->second) {
                                std::string text;
                                for (const std::string& step :
                                     path) {
                                    if (!text.empty()) text += ".";
                                    text +=
                                        step == "[]" ? "*" : step;
                                }
                                joinedPaths.push_back(
                                    std::move(text));
                            }
                        }
                        if (genericDispatch && source == 0) {
                            opCall.borrowFromReceiver = true;
                            opCall.borrowReceiverPaths =
                                std::move(joinedPaths);
                        } else {
                            const size_t argIndex =
                                genericDispatch ? source - 1
                                                : source;
                            opCall.borrowSourceArgs.push_back(
                                argIndex);
                            if (!joinedPaths.empty()) {
                                opCall.borrowSourcePaths[argIndex] =
                                    std::move(joinedPaths);
                            }
                        }
                    }
                    if (!opCall.borrowSourceArgs.empty()) {
                        opCall.borrowSourceArg =
                            opCall.borrowSourceArgs.front();
                    }
                    if (opSignature->viewReturnSources().size() ==
                        1) {
                        operatorSource =
                            *opSignature->viewReturnSources().begin();
                    }
                } else {
                    // Unproven (bound dispatch inside the
                    // generic definition): the candidate
                    // may-set of both borrow-typed operands.
                    opCall.borrowFromCandidateInputs = true;
                }
            }
            appendInst(context, blockIndex, std::move(opCall));
            if (negate) {
                const std::string negated = context.tempName();
                appendInst(context, blockIndex,
                    MirUnaryInst{negated, "not", MirValue{result, "Bool", false}, "Bool"});
                result = negated;
            } else if (ordering) {
                const std::string compared = context.tempName();
                appendInst(context, blockIndex,
                    MirBinaryInst{compared, binaryOpName(binary->op, binary->span),
                        MirValue{result, "Int32", false}, MirValue{"0", "Int32", false}, "Bool"});
                result = compared;
            }
            std::vector<MirTemporaryDrop> borrowedOwners = left.borrowedOwners;
            for (const auto& owner : right.borrowedOwners) {
                appendUniqueTemporaryDrop(borrowedOwners, owner);
            }
            const ResolvedType* resultResolvedType = sema.lookupExprType(expr);
            if (resultResolvedType && hasBorrowedStorage(*resultResolvedType)) {
                MirValue resultValue{result, type, false};
                resultValue.borrowedOwners = std::move(borrowedOwners);
                stampBorrowPlaceKind(resultValue, resultResolvedType);
                if (operatorSource.has_value()) {
                    const MirValue& source =
                        *operatorSource == 0 ? left : right;
                    resultValue.borrowRootKey =
                        source.bindingKey.empty()
                            ? source.borrowRootKey
                            : source.bindingKey;
                    resultValue.borrowRootName =
                        !source.bindingKey.empty()
                            ? source.text
                            : (source.borrowRootName.empty()
                                   ? source.text
                                   : source.borrowRootName);
                    resultValue.borrowRootKind =
                        source.bindingKey.empty()
                            ? source.borrowRootKind
                            : source.placeKind;
                    resultValue.borrowPath = source.borrowPath;
                }
                return resultValue;
            }
            appendTemporaryDrops(context, blockIndex, borrowedOwners);
            MirValue resultValue{result, type, false};
            stampBorrowPlaceKind(resultValue, resultResolvedType);
            return resultValue;
        }

        const MirValue left = lowerExpr(sema, binary->left.get(), context, blockIndex);
        if (left.terminates) {
            return left;
        }
        const MirValue right = lowerExpr(sema, binary->right.get(), context, blockIndex);
        if (right.terminates) {
            return right;
        }
        const std::string result = context.tempName();
        const std::string type = exprType(sema, expr);
        const std::string opName = binaryOpName(binary->op, binary->span);
        appendInst(context, blockIndex, MirBinaryInst{
            result, opName, left, right, type,
            overflowCheckForBinary(opName, type)});
        std::vector<MirTemporaryDrop> borrowedOwners = left.borrowedOwners;
        for (const auto& owner : right.borrowedOwners) {
            appendUniqueTemporaryDrop(borrowedOwners, owner);
        }
        const ResolvedType* resultResolvedType = sema.lookupExprType(expr);
        if (resultResolvedType && hasBorrowedStorage(*resultResolvedType)) {
            MirValue resultValue{result, type, false};
            resultValue.borrowedOwners = std::move(borrowedOwners);
            return resultValue;
        }
        appendTemporaryDrops(context, blockIndex, borrowedOwners);
        return MirValue{result, type, false};
    }
    if (auto* shapeInit = dynamic_cast<const ShapeInitExpr*>(expr)) {
        const std::string type = exprType(sema, expr);
        const std::string result = context.tempName();
        appendInst(context, blockIndex, MirBindingInst{false, result, type, std::nullopt});
        MirValue object{result, type, false};
        stampBorrowPlaceKind(object, sema.lookupExprType(expr));
        for (const auto& field : shapeInit->fields) {
            const MirValue fieldValue = lowerExpr(sema, field.value.get(), context, blockIndex);
            if (fieldValue.terminates) {
                return fieldValue;
            }
            MirStoreFieldInst storeField{object, field.name, fieldValue};
            if (const ResolvedType* shapeType = sema.lookupExprType(expr)) {
                if (const auto declared =
                        sema.declaredFieldType(*shapeType, field.name)) {
                    storeField.plainCopyOut =
                        sema.isPlainCopyType(*declared);
                }
            }
            appendInst(context, blockIndex, std::move(storeField));
        }
        return object;
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        if (const auto ctorIt = sema.result().choiceConstructors.find(call);
            ctorIt != sema.result().choiceConstructors.end()) {
            std::vector<MirValue> payloads;
            payloads.reserve(call->args.size());
            for (const auto& arg : call->args) {
                MirValue payload = lowerExpr(sema, arg.get(), context, blockIndex);
                if (payload.terminates) {
                    return payload;
                }
                payloads.push_back(std::move(payload));
            }

            const std::string result = context.tempName();
            MirChoiceMakeInst choice{
                result,
                ctorIt->second.resultType.describeQualified(),
                ctorIt->second.variantName,
                std::move(payloads)};
            choice.borrowCarrierResult =
                typeCarriesBorrow(ctorIt->second.resultType);
            for (const ResolvedType& payloadType :
                 ctorIt->second.payloadTypes) {
                choice.payloadPlainCopyOut.push_back(
                    sema.isPlainCopyType(payloadType));
            }
            appendInst(context, blockIndex, std::move(choice));
            MirValue resultValue{result, exprType(sema, expr), false};
            stampBorrowPlaceKind(
                resultValue, &ctorIt->second.resultType);
            return resultValue;
        }

        auto callBuiltinTag = builtinCallTag(sema, call);
        std::string callee;
        std::vector<MirValue> args;
        std::optional<MirValue> builtinReceiver;
        std::optional<MirValue> methodReceiver;
        const Expr* methodReceiverExpr = nullptr;
        const ResolvedType* methodReceiverType = nullptr;
        std::optional<MethodSignature> methodSignature;
        // Receiver lowered to a borrowed place address (Vec growth):
        // it names the owner's slot, so it is never a temporary to drop.
        bool receiverIsBorrowedPlace = false;
        // Safe conversion `x.to[T]()`: the receiver is the member
        // object under the index callee; it lowers as the builtin
        // receiver (a plain integer copy, never mutated), exactly
        // like the checked_* family.
        const bool isToConversion = callBuiltinTag.has_value() &&
            callBuiltinTag->find(".to[") != std::string::npos;
        const ResolvedType* calleeType = sema.lookupExprType(call->callee.get());
        const bool closureCall = !callBuiltinTag.has_value() && calleeType &&
            calleeType->name == "Fn" && !calleeType->params.empty() &&
            !sema.lookupCallableSignature(call->callee.get()) &&
            !sema.lookupMethodSignature(call->callee.get(), call->args.size())
                 .has_value();
        std::vector<MirTemporaryDrop> closureReceiverDrops;
        if (isToConversion) {
            const auto* indexCallee =
                dynamic_cast<const IndexExpr*>(call->callee.get());
            const auto* toMember = indexCallee
                ? dynamic_cast<const MemberExpr*>(indexCallee->object.get())
                : nullptr;
            if (toMember) {
                const MirValue receiver =
                    lowerExpr(sema, toMember->object.get(), context, blockIndex);
                if (receiver.terminates) {
                    return receiver;
                }
                methodReceiver = receiver;
                methodReceiverExpr = toMember->object.get();
                methodReceiverType = sema.lookupExprType(methodReceiverExpr);
                builtinReceiver = receiver;
                callee = receiver.text + ".to";
            }
        } else if (closureCall) {
            MirValue receiver = lowerExpr(sema, call->callee.get(), context, blockIndex);
            if (receiver.terminates) {
                return receiver;
            }
            callee = receiver.text;
            callBuiltinTag = std::string("Closure.call");
            if (!sema.isPlaceExpression(call->callee.get()) &&
                !calleeType->isPlain()) {
                if (!calleeType->viewKind.empty()) {
                    // A borrowed closure receiver (`arena.get(id)(1)`,
                    // `pool.get(id)(1)`): the fat pointer is a copy
                    // viewing the owner's environment, so dropping
                    // it would free the owner's closure. Only the
                    // temporary owners behind the borrow drop.
                    closureReceiverDrops = receiver.borrowedOwners;
                } else if (dynamic_cast<const MemberExpr*>(call->callee.get()) ||
                    dynamic_cast<const IndexExpr*>(call->callee.get())) {
                    // A projection receiver (`make().f(41)`,
                    // `holders[0].f(1)` through a temporary) is a
                    // loaded copy of the owner's closure field: the
                    // owner drops it, exactly once, after the call.
                    // Dropping the copy instead freed the
                    // environment while leaking the owner's other
                    // fields, and a borrowed payload projection
                    // (`anchor.get().f(1)`) must drop nothing.
                    closureReceiverDrops = receiver.borrowedOwners;
                } else {
                    // An owned closure temporary (move literal,
                    // returned closure, if/pick result) drops after
                    // the call so its environment is freed exactly
                    // once.
                    closureReceiverDrops.push_back(MirTemporaryDrop{
                        receiver.text, calleeType->describeQualified(),
                        receiver.bindingKey});
                }
            }
            builtinReceiver = std::move(receiver);
        } else if (auto* memberCallee = dynamic_cast<const MemberExpr*>(call->callee.get())) {
            methodSignature = sema.lookupMethodSignature(call->callee.get(), call->args.size());
            if (methodSignature.has_value()) {
                methodReceiverExpr = memberCallee->object.get();
                methodReceiverType = sema.lookupExprType(methodReceiverExpr);
                // Vec push/try_push/pop write the buffer header back
                // into the owner slot, so a projection receiver must
                // lower to its place address, not a loaded copy whose
                // growth would be lost (and whose old buffer would be
                // freed twice). Ident and ref-mut-view receivers already
                // name the owner slot. Pool storage is inline in the
                // owner value, so every Pool method on a projection
                // (field, Array element, Span element) needs the same
                // place address: alloc/reset/get_mut write the header
                // and slots in place, and get/try_get return a borrow
                // of the owner's slot, never of a detached copy. Arena
                // needs no place: its handle copy names the same heap
                // storage. Queue try_push stores like push, so it
                // writes the header back too.
                const bool poolReceiver = methodSignature->isBuiltin &&
                    methodSignature->receiverType.name == "Pool" &&
                    methodSignature->name != "take";
                const bool poolMutating = poolReceiver &&
                    (methodSignature->name == "alloc" ||
                     methodSignature->name == "try_alloc" ||
                     methodSignature->name == "get_mut" ||
                     methodSignature->name == "try_get_mut" ||
                     methodSignature->name == "reset");
                const bool ownerPlaceReceiver = methodSignature->isBuiltin &&
                    ((methodSignature->receiverType.name == "Vec" &&
                      (methodSignature->name == "push" ||
                       methodSignature->name == "try_push" ||
                       methodSignature->name == "pop")) ||
                     // Set/Map/Queue mutation likewise writes the
                     // storage header back into the owner slot.
                     ((methodSignature->receiverType.name == "Set" ||
                       methodSignature->receiverType.name == "Map") &&
                      (methodSignature->name == "insert" ||
                       methodSignature->name == "remove")) ||
                     (methodSignature->receiverType.name == "Queue" &&
                      (methodSignature->name == "push" ||
                       methodSignature->name == "try_push" ||
                       methodSignature->name == "pop")) ||
                     poolReceiver);
                std::optional<MirValue> placeReceiver;
                if (ownerPlaceReceiver &&
                    (dynamic_cast<const MemberExpr*>(methodReceiverExpr) ||
                     dynamic_cast<const IndexExpr*>(methodReceiverExpr))) {
                    const std::string receiverType = exprType(sema, methodReceiverExpr);
                    const bool mutablePlace = !poolReceiver || poolMutating;
                    const std::string viewType =
                        receiverType.rfind("ref ", 0) == 0
                            ? receiverType
                            : (mutablePlace ? "ref mut " : "ref ") +
                                  receiverType;
                    placeReceiver = lowerBorrowPlace(
                        sema, methodReceiverExpr, viewType, context,
                        blockIndex, mutablePlace);
                }
                receiverIsBorrowedPlace = placeReceiver.has_value();
                const MirValue receiver = placeReceiver.has_value()
                    ? *placeReceiver
                    : lowerExpr(sema, memberCallee->object.get(), context, blockIndex);
                if (receiver.terminates) {
                    return receiver;
                }
                methodReceiver = receiver;
                if (callBuiltinTag.has_value()) {
                    callee = receiver.text + "." + memberCallee->member;
                    builtinReceiver = receiver;
                } else {
                    callee = methodSignature->receiverType.name + "." + memberCallee->member;
                    args.push_back(receiver);
                }
            } else {
                callee = calleeText(call->callee.get());
            }
        } else {
            callee = calleeText(call->callee.get());
        }

        const FunctionSignature* callableSignature = methodSignature.has_value()
            ? &methodSignature->function
            : sema.lookupCallableSignature(call->callee.get());
        const ResolvedType* callResultResolvedType = sema.lookupExprType(expr);
        // Implicit fn provenance: a result containing `fn`
        // carries its captures' borrow sources exactly like
        // a carrier result, so the same source stamps apply.
        const bool callResultCarriesBorrowedStorage =
            callResultResolvedType &&
            (hasBorrowedStorage(*callResultResolvedType) ||
             typeContainsFnValue(*callResultResolvedType));
        std::vector<MirTemporaryDrop> postCallDrops;
        std::vector<MirTemporaryDrop> receiverPostCallDrops;
        std::vector<MirTemporaryDrop> returnedBorrowOwners;
        const bool returnsBorrowFromReceiver = methodSignature.has_value() && callResultCarriesBorrowedStorage &&
            methodReturnsBorrowFromReceiver(*methodSignature);
        if (methodReceiver.has_value() && methodReceiverExpr && methodReceiverType) {
            if (returnsBorrowFromReceiver) {
                for (const auto& owner : methodReceiver->borrowedOwners) {
                    appendUniqueTemporaryDrop(returnedBorrowOwners, owner);
                }
                if (methodReceiverType->name != "Arena" && methodReceiverType->name != "Pool" && hasOwnedTupleField(*methodReceiverType) &&
                    !methodReceiver->projectionBorrow &&
                    !sema.isPlaceExpression(methodReceiverExpr)) {
                    appendUniqueTemporaryDrop(
                        returnedBorrowOwners,
                        MirTemporaryDrop{methodReceiver->text, methodReceiverType->describeQualified(), methodReceiver->bindingKey});
                }
            } else {
                for (const auto& owner : methodReceiver->borrowedOwners) {
                    appendUniqueTemporaryDrop(receiverPostCallDrops, owner);
                }
                if (methodSignature.has_value() && methodSignature->receiverType.isView() &&
                    methodReceiverType->name != "Arena" && methodReceiverType->name != "Pool" && hasOwnedTupleField(*methodReceiverType) &&
                    !receiverIsBorrowedPlace && !methodReceiver->projectionBorrow &&
                    !sema.isPlaceExpression(methodReceiverExpr)) {
                    appendUniqueTemporaryDrop(
                        receiverPostCallDrops,
                        MirTemporaryDrop{methodReceiver->text, methodReceiverType->describeQualified(), methodReceiver->bindingKey});
                }
            }
        }

        args.reserve(args.size() + call->args.size());
        for (size_t i = 0; i < call->args.size(); ++i) {
            const Expr* argumentExpr = call->args[i].get();
            MirValue loweredArg = lowerExpr(sema, argumentExpr, context, blockIndex);
            if (loweredArg.terminates) {
                return loweredArg;
            }
            const ResolvedType* argumentType = sema.lookupExprType(argumentExpr);
            const ResolvedType* parameterType = callableSignature && i < callableSignature->paramTypes.size()
                ? &callableSignature->paramTypes[i]
                : nullptr;
            const bool borrowedRuntimePrint = callee == "print" || callee == "println";
            const bool borrowedParameter = parameterType && parameterType->isView();
            const bool transfersArgument = parameterType && parameterType->isOwned();
            const bool returnsBorrowFromArg = callReturnsBorrowFromArgument(
                    callableSignature,
                    methodSignature.has_value() ? &*methodSignature : nullptr,
                    i) ||
                // A closure returning borrowed storage (Str) may
                // return one of its arguments; keep argument owners
                // alive with the result instead of dropping them
                // after the call.
                (closureCall && callResultCarriesBorrowedStorage);
            if (returnsBorrowFromArg && callResultCarriesBorrowedStorage) {
                for (const auto& owner : loweredArg.borrowedOwners) {
                    appendUniqueTemporaryDrop(returnedBorrowOwners, owner);
                }
                if (argumentType && argumentType->name != "Arena" && argumentType->name != "Pool" && hasOwnedTupleField(*argumentType) &&
                    !loweredArg.projectionBorrow &&
                    !sema.isPlaceExpression(argumentExpr)) {
                    appendUniqueTemporaryDrop(
                        returnedBorrowOwners,
                        MirTemporaryDrop{loweredArg.text, argumentType->describeQualified(), loweredArg.bindingKey});
                }
            } else {
                for (const auto& owner : loweredArg.borrowedOwners) {
                    appendUniqueTemporaryDrop(postCallDrops, owner);
                }
                if (argumentType && argumentType->name != "Arena" && argumentType->name != "Pool" && hasOwnedTupleField(*argumentType) &&
                    !loweredArg.projectionBorrow &&
                    !sema.isPlaceExpression(argumentExpr) && !transfersArgument &&
                    (borrowedRuntimePrint || borrowedParameter)) {
                    appendUniqueTemporaryDrop(
                        postCallDrops,
                        MirTemporaryDrop{loweredArg.text, argumentType->describeQualified(), loweredArg.bindingKey});
                }
            }
            args.push_back(std::move(loweredArg));
        }
        for (const auto& drop : closureReceiverDrops) {
            // A closure result carrying a borrow may point into
            // the receiver environment, so an owned receiver
            // temporary (move literal, projection owner) drops
            // with the result's consumer, not right after the
            // call: `println((move || text.as_str())())` reads
            // the environment through the result. Binding the
            // result past the statement is still rejected by
            // the MIR temporary-escape check.
            if (closureCall && callResultCarriesBorrowedStorage) {
                appendUniqueTemporaryDrop(returnedBorrowOwners, drop);
            } else {
                appendUniqueTemporaryDrop(receiverPostCallDrops, drop);
            }
        }
        postCallDrops.insert(postCallDrops.begin(), receiverPostCallDrops.begin(), receiverPostCallDrops.end());
        const auto appendPostCallDrops = [&]() {
            for (auto it = postCallDrops.rbegin(); it != postCallDrops.rend(); ++it) {
                appendInst(context, blockIndex, MirDropInst{it->name, it->type, it->bindingKey});
            }
        };

        const std::string type = exprType(sema, expr);
        const auto callExternalInfo = externalCallInfo(sema, call, callee, type);
        // Every argument the return may-set names is a
        // borrow source, not only the first: a multi-source
        // return's provenance is the whole set.
        // Only a result that actually carries borrowed
        // storage at this instantiation stamps borrow
        // sources: a generic identity `pair[T](first, _) -> T`
        // proven source {0} returns an owned `Vec[Color]`
        // here, and stamping the temporary argument as a
        // borrow source rejected the binding as a temporary
        // escape. A carrier instantiation (`T = Str`) still
        // stamps exactly the proven sources.
        std::vector<size_t> borrowSourceArgs;
        for (size_t i = 0;
             callResultCarriesBorrowedStorage &&
             i < call->args.size();
             ++i) {
            // A proven source whose instantiated argument
            // type cannot carry provenance (a generic `T`
            // instantiated plain/owned, captured by `move`
            // into the returned closure's environment)
            // borrows no owner at this call: stamping the
            // temporary argument rejected the binding as a
            // temporary escape.
            const ResolvedType* argResolvedType =
                sema.lookupExprType(call->args[i].get());
            if (argResolvedType &&
                !sema.typeMayCarryFnProvenance(
                    *argResolvedType)) {
                continue;
            }
            if (callReturnsBorrowFromArgument(
                    callableSignature,
                    methodSignature.has_value() ? &*methodSignature : nullptr,
                    i)) {
                const size_t receiverOffset =
                    methodReceiver.has_value() && !callBuiltinTag.has_value()
                        ? 1
                        : 0;
                borrowSourceArgs.push_back(receiverOffset + i);
            }
        }
        const std::optional<size_t> borrowSourceArg =
            borrowSourceArgs.empty()
                ? std::nullopt
                : std::optional<size_t>(borrowSourceArgs.front());
        const bool borrowFromReceiver = returnsBorrowFromReceiver;
        // Path confinement per borrow source, from the same
        // return equation that proved the may-set: the MIR
        // gate records provenance at `root.<path>` so a
        // disjoint-field mutation stays legal at build.
        std::map<size_t, std::vector<std::string>>
            borrowSourcePaths;
        std::vector<std::string> borrowReceiverPaths;
        if (callableSignature &&
            callableSignature->viewReturnSourceProven) {
            const auto joinPaths =
                [](const std::set<std::vector<std::string>>& paths) {
                    std::vector<std::string> joined;
                    for (const auto& path : paths) {
                        std::string text;
                        for (const std::string& step : path) {
                            if (!text.empty()) text += ".";
                            text += step == "[]" ? "*" : step;
                        }
                        joined.push_back(std::move(text));
                    }
                    return joined;
                };
            if (borrowFromReceiver) {
                if (const auto paths =
                        callableSignature->viewReturnSourcePaths
                            .find(0);
                    paths != callableSignature
                                 ->viewReturnSourcePaths.end()) {
                    borrowReceiverPaths = joinPaths(paths->second);
                }
            }
            for (const size_t sourceIndex : borrowSourceArgs) {
                // args index back to signature source index:
                // a user-method receiver rides in args[0].
                const size_t signatureIndex =
                    sourceIndex +
                    (callBuiltinTag.has_value() &&
                             callableSignature->receiverType
                                 .has_value()
                         ? 1
                         : 0);
                if (const auto paths =
                        callableSignature->viewReturnSourcePaths
                            .find(signatureIndex);
                    paths != callableSignature
                                 ->viewReturnSourcePaths.end()) {
                    borrowSourcePaths[sourceIndex] =
                        joinPaths(paths->second);
                }
            }
        }
        // Identity only for a resolved local/imported declaration:
        // builtin, runtime print, and foreign calls keep their own
        // resolution metadata and must not claim a module symbol.
        // A generic call/method is a resolved declaration too (the
        // template or generic-impl method), so it carries the
        // identity under its Generic.call/Generic.method tag:
        // monomorphization resolves the template by symbol first,
        // and the MIR closure-escape summary resolves the callee
        // whose parameter summary decides the escape.
        const bool genericCall = callBuiltinTag.has_value() &&
            (*callBuiltinTag == "Generic.call" ||
             *callBuiltinTag == "Generic.method");
        const std::string calleeSymbol =
            callableSignature &&
                    (!callBuiltinTag.has_value() || genericCall) &&
                    !callExternalInfo.has_value() && callee != "print" &&
                    callee != "println"
                ? callableSignature->identity
                : std::string{};
        // Monomorphization and contract provenance (PRD section 22
        // points 1-3) ride on the call instruction.
        std::vector<std::string> callTypeArgs;
        if (const auto instantiationIt =
                sema.result().callInstantiations.find(call);
            instantiationIt != sema.result().callInstantiations.end()) {
            for (const auto& typeArg : instantiationIt->second.typeArgs) {
                callTypeArgs.push_back(typeArg.describeQualified());
            }
        }
        const std::string callContract =
            methodSignature.has_value() ? methodSignature->contractName
                                        : std::string{};
        const std::string callContractIdentity =
            methodSignature.has_value()
                ? methodSignature->contractIdentity
                : std::string{};
        // Parameter-kind stamps for the move/borrow dataflow: the
        // resolved signature is the truth for builtin, foreign,
        // closure, and print calls too, not only for callees that
        // resolve to a MirFunction in the program.
        MirPlaceKind receiverParamKind = MirPlaceKind::Unknown;
        if (builtinReceiver.has_value()) {
            receiverParamKind = methodSignature.has_value()
                ? mirPlaceKind(&methodSignature->receiverType)
                : MirPlaceKind::Plain;
            // Closure call and `x.to[T]()` receivers are read,
            // never consumed or borrowed as a place; static
            // constructors carry no receiver value at all.
        }
        std::vector<MirPlaceKind> argParamKinds;
        argParamKinds.reserve(args.size());
        const size_t stampReceiverOffset =
            methodReceiver.has_value() && !callBuiltinTag.has_value()
                ? 1
                : 0;
        for (size_t i = 0; i < args.size(); ++i) {
            if (i < stampReceiverOffset && methodSignature.has_value()) {
                argParamKinds.push_back(
                    mirPlaceKind(&methodSignature->receiverType));
                continue;
            }
            const size_t argIndex = i - stampReceiverOffset;
            if (closureCall && calleeType &&
                argIndex + 1 < calleeType->params.size()) {
                argParamKinds.push_back(
                    mirPlaceKind(&calleeType->params[argIndex]));
            } else if (callee == "print" || callee == "println") {
                // Runtime print reads its argument: an owned place
                // stays owned by the caller (a plain read, allowed
                // while a ref mut borrow of it is live).
                argParamKinds.push_back(MirPlaceKind::Plain);
            } else if (callBuiltinTag.has_value() &&
                       *callBuiltinTag == "Anchor.new") {
                argParamKinds.push_back(MirPlaceKind::Owned);
            } else if (callableSignature &&
                       argIndex < callableSignature->paramTypes.size()) {
                ResolvedType paramType =
                    callableSignature->paramTypes[argIndex];
                if (const auto instantiationIt =
                        sema.result().callInstantiations.find(call);
                    instantiationIt !=
                        sema.result().callInstantiations.end() &&
                    !callableSignature->typeParams.empty()) {
                    paramType = substituteType(
                        paramType,
                        buildTypeBindings(
                            callableSignature->typeParams,
                            instantiationIt->second.typeArgs));
                }
                argParamKinds.push_back(mirPlaceKind(&paramType));
            } else if (callBuiltinTag.has_value() &&
                       (*callBuiltinTag == "Char.from" ||
                        *callBuiltinTag == "Arena.new" ||
                        *callBuiltinTag == "Pool.new")) {
                // Static constructors over a plain/view argument:
                // the argument place is read, not consumed.
                argParamKinds.push_back(MirPlaceKind::Plain);
            } else {
                argParamKinds.push_back(MirPlaceKind::Unknown);
            }
        }

        // Implicit fn provenance store effects, stamped for
        // the MIR gate (see MirCallInst::storeEffects).
        // Input indices count the builtin receiver as 0 when
        // present, then the arguments.
        std::vector<MirCallInst::StoreEffect> callStoreEffects;
        {
            const std::string tag = callBuiltinTag.value_or("");
            const bool builtinStoring =
                tag == "Vec.push" || tag == "Vec.try_push" ||
                tag == "Queue.push" || tag == "Queue.try_push" ||
                tag == "Set.insert" || tag == "Map.insert" ||
                tag == "Vec.replace" || tag == "Array.replace" ||
                tag == "Arena.alloc" || tag == "Arena.try_alloc" ||
                tag == "Pool.alloc" || tag == "Pool.try_alloc";
            if (builtinStoring && builtinReceiver.has_value()) {
                // Only a stored value that may carry implicit
                // provenance binds its source owners to the
                // receiver place; storing a plain copy
                // (`set.insert(three)`) borrows nothing.
                MirCallInst::StoreEffect effect;
                effect.target = 0;
                const std::vector<size_t> candidates =
                    tag == "Map.insert"
                        ? std::vector<size_t>{1, 2}
                        : (tag == "Vec.replace" ||
                                   tag == "Array.replace"
                               ? std::vector<size_t>{2}
                               : std::vector<size_t>{1});
                for (const size_t source : candidates) {
                    const size_t argIndex = source - 1;
                    const ResolvedType* argType =
                        argIndex < call->args.size()
                            ? sema.lookupExprType(
                                  call->args[argIndex].get())
                            : nullptr;
                    if (!argType ||
                        sema.typeMayCarryFnProvenance(*argType)) {
                        effect.sources.push_back(source);
                    }
                }
                if (!effect.sources.empty()) {
                    callStoreEffects.push_back(std::move(effect));
                }
            } else if (!callExternalInfo.has_value() &&
                       callee != "print" && callee != "println" &&
                       (callableSignature || closureCall)) {
                // Signature input types in signature index
                // space (receiver is 0 for a method).
                std::vector<std::optional<ResolvedType>>
                    signatureInputs;
                if (callableSignature &&
                    callableSignature->receiverType.has_value()) {
                    signatureInputs.push_back(
                        callableSignature->receiverType);
                }
                if (closureCall && calleeType) {
                    // The closure value itself is input 0 in
                    // MIR input space; its parameters follow.
                    signatureInputs.push_back(*calleeType);
                    for (size_t i = 0;
                         i + 1 < calleeType->params.size(); ++i) {
                        signatureInputs.push_back(
                            calleeType->params[i]);
                    }
                } else if (callableSignature) {
                    for (const auto& param :
                         callableSignature->paramTypes) {
                        signatureInputs.push_back(param);
                    }
                }
                // Signature index -> MIR input index: a
                // builtin receiver rides outside args, a user
                // method receiver is args[0], a plain
                // function has no receiver input.
                const auto inputIndex = [&](size_t signatureIndex) {
                    if (closureCall) {
                        return signatureIndex;
                    }
                    if (callableSignature &&
                        callableSignature->receiverType.has_value() &&
                        builtinReceiver.has_value()) {
                        return signatureIndex;
                    }
                    if (callableSignature &&
                        callableSignature->receiverType.has_value()) {
                        return signatureIndex;
                    }
                    return signatureIndex;
                };
                if (callableSignature &&
                    !callableSignature->storeEffects.empty()) {
                    for (const auto& [target, effect] :
                         callableSignature->storeEffects) {
                        MirCallInst::StoreEffect stamped;
                        stamped.target = inputIndex(target);
                        for (const size_t source : effect.sources) {
                            stamped.sources.push_back(
                                inputIndex(source));
                        }
                        stamped.staticClaims.assign(
                            effect.staticClaims.begin(),
                            effect.staticClaims.end());
                        callStoreEffects.push_back(
                            std::move(stamped));
                    }
                } else if (!callableSignature ||
                           !callableSignature
                                ->storeEffectsProven) {
                    // Unproven callee: every provenance input
                    // may be stored into every `ref mut`
                    // fn-container input.
                    for (size_t target = 0;
                         target < signatureInputs.size();
                         ++target) {
                        const auto& targetType =
                            signatureInputs[target];
                        // The target place must be able to
                        // hold a closure: an fn-containing
                        // type (nominal fields expanded) or a
                        // generic that may instantiate as one.
                        // A plain carrier container
                        // (`ref mut Vec[Span[T]]`) cannot store
                        // a closure, so binding its sources
                        // would over-guard ordinary calls.
                        if (!targetType.has_value() ||
                            targetType->viewKind != "ref mut" ||
                            !(sema.typeContainsFnNominal(
                                  *targetType) ||
                              (typeMayCarryBorrow(*targetType) &&
                               !typeCarriesBorrow(
                                   *targetType)))) {
                            continue;
                        }
                        MirCallInst::StoreEffect effect;
                        effect.target = inputIndex(target);
                        for (size_t source = 0;
                             source < signatureInputs.size();
                             ++source) {
                            if (source == target) {
                                continue;
                            }
                            const auto& sourceType =
                                signatureInputs[source];
                            if (sourceType.has_value() &&
                                typeMayCarryProvenance(
                                    *sourceType)) {
                                effect.sources.push_back(
                                    inputIndex(source));
                            }
                        }
                        if (!effect.sources.empty()) {
                            callStoreEffects.push_back(
                                std::move(effect));
                        }
                    }
                }
            }
        }
        if (type == "Unit") {
            MirCallInst inst{
                std::nullopt, callee, std::move(args), type, callBuiltinTag, callExternalInfo, builtinReceiver, calleeSymbol, borrowSourceArg, borrowSourceArgs, borrowFromReceiver};
            inst.typeArgs = callTypeArgs;
            inst.contractName = callContract;
            inst.contractIdentity = callContractIdentity;
            inst.argParamKinds = argParamKinds;
            inst.receiverParamKind = receiverParamKind;
            inst.borrowSourcePaths = borrowSourcePaths;
            inst.borrowReceiverPaths = borrowReceiverPaths;
            inst.storeEffects = callStoreEffects;
            appendInst(context, blockIndex, std::move(inst));
            appendPostCallDrops();
            return MirValue{"unit", "Unit", true};
        }

        const std::string result = context.tempName();
        std::optional<MirValue> borrowSourceValue;
        if (borrowFromReceiver && builtinReceiver.has_value()) {
            borrowSourceValue = builtinReceiver;
        } else if (borrowFromReceiver && methodReceiver.has_value() &&
                   !args.empty()) {
            // User-method receiver is args[0]; keep the borrow
            // root chain for a later call taking this result.
            borrowSourceValue = args.front();
        } else if (borrowSourceArg.has_value() &&
                   *borrowSourceArg < args.size()) {
            borrowSourceValue = args[*borrowSourceArg];
        }
        MirCallInst inst{
            result, callee, std::move(args), type, callBuiltinTag, callExternalInfo, builtinReceiver, calleeSymbol, borrowSourceArg, borrowSourceArgs, borrowFromReceiver};
        inst.typeArgs = callTypeArgs;
        inst.contractName = callContract;
        inst.contractIdentity = callContractIdentity;
        inst.argParamKinds = std::move(argParamKinds);
        inst.receiverParamKind = receiverParamKind;
        inst.borrowSourcePaths = borrowSourcePaths;
        inst.borrowReceiverPaths = borrowReceiverPaths;
        inst.storeEffects = callStoreEffects;
        // Borrow provenance stamps the source indices cannot
        // express: a closure result may borrow a capture
        // or a borrow-typed argument (may-set), and a callee
        // whose returns are all static borrows no owner.
        inst.borrowFromClosureInputs =
            closureCall && callResultCarriesBorrowedStorage;
        // Builtin element move-out (pop/remove/replace and the
        // try-push hand-back) transfers the element's closure
        // environment out of the container with the result;
        // stamp it so provenance roots at the adopting place,
        // never at the container (pushing the container after
        // a pop stays legal).
        inst.borrowEnvResult = callBuiltinTag.has_value() &&
            (*callBuiltinTag == "Vec.pop" ||
             *callBuiltinTag == "Vec.try_push" ||
             *callBuiltinTag == "Vec.replace" ||
             *callBuiltinTag == "Array.replace" ||
             *callBuiltinTag == "Queue.pop" ||
             *callBuiltinTag == "Queue.try_push" ||
             *callBuiltinTag == "Map.insert" ||
             *callBuiltinTag == "Map.remove") &&
            (type.find("fn(") != std::string::npos ||
             callResultCarriesBorrowedStorage);
        const bool borrowSourceProven =
            (callableSignature &&
             callableSignature->viewReturnSourceProven) ||
            (methodSignature.has_value() &&
             (methodSignature->function.viewReturnSourceProven ||
              (methodSignature->isBuiltin &&
               (methodSignature->viewReturnFromReceiver ||
                methodSignature->viewReturnSourceArg.has_value()))));
        // A derived static source (no borrow-typed input in
        // the signature derivation) is not proof by itself:
        // an Fn-typed input's captures are invisible to the
        // derivation, so only a body-proven static return
        // stamps static here. An unproven derived static
        // falls through to the candidate may-set below, which
        // records the Fn/borrow inputs and records static
        // only when that set is genuinely empty.
        inst.borrowStaticResult = !closureCall &&
            callResultCarriesBorrowedStorage &&
            callReturnsStaticBorrow(callableSignature) &&
            borrowSourceProven;
        // A carrier/borrow result whose source is not body-proven
        // (a contract or generic-bound method, an export summary
        // the body walk could not prove, a local fn whose returns
        // merge several parameter sources into one derived index)
        // may borrow any borrow-typed input, not only the derived
        // source above -- and no owner outside that input set,
        // because a safe body may only return a borrow of a
        // borrow-typed parameter/receiver or a static. Stamp the
        // candidate may-set so the MIR gate tracks exactly the
        // frontend multi-candidate owners instead of treating
        // the result as unknown (which kept a rebound carrier
        // bound to its previous owner forever). Builtin and
        // foreign results keep their existing stamps/unknown
        // provenance; a generic call/method is a user declaration
        // and is included.
        const bool exactBorrowSource =
            borrowSourceArg.has_value() || borrowFromReceiver;
        inst.borrowFromCandidateInputs = !closureCall &&
            !inst.borrowStaticResult &&
            !callExternalInfo.has_value() &&
            (!callBuiltinTag.has_value() || genericCall) &&
            callResultResolvedType &&
            typeMayCarryProvenance(*callResultResolvedType) &&
            !(exactBorrowSource && borrowSourceProven);
        appendInst(context, blockIndex, std::move(inst));
        appendPostCallDrops();
        MirValue resultValue{result, type, false};
        resultValue.borrowedOwners = std::move(returnedBorrowOwners);
        stampBorrowPlaceKind(resultValue, callResultResolvedType);
        // A borrow result names its source root on the value too,
        // so a later call taking this temp as its borrow source
        // (`choose_view(outer.as_str())`) keeps the chain.
        const MirValue* borrowSource = borrowSourceValue.has_value()
            ? &*borrowSourceValue
            : nullptr;
        if (borrowSource) {
            resultValue.borrowRootKey = borrowSource->bindingKey.empty()
                ? borrowSource->borrowRootKey
                : borrowSource->bindingKey;
            resultValue.borrowRootName = !borrowSource->bindingKey.empty()
                ? borrowSource->text
                : (borrowSource->borrowRootName.empty()
                       ? borrowSource->text
                       : borrowSource->borrowRootName);
            resultValue.borrowRootKind = borrowSource->bindingKey.empty()
                ? borrowSource->borrowRootKind
                : borrowSource->placeKind;
            resultValue.borrowPath = borrowSource->borrowPath;
        }
        return resultValue;
    }

    if (auto* closure = dynamic_cast<const ClosureExpr*>(expr)) {
        return lowerClosureExpr(sema, closure, context, blockIndex);
    }

    if (auto* fstring = dynamic_cast<const FStringExpr*>(expr)) {
        // Literal segments and interpolated values in source order
        // under one builtin tag; the backend expands the builtin
        // Show subset and rejects user/derived Show by name.
        // Interpolation borrows each value (Show takes `ref self`),
        // so a place keeps its owner, while an owned temporary
        // (a nested f-string, `view.to_string()`, a `show()` call)
        // is dropped exactly once after the expansion, mirroring a
        // borrowed call argument.
        std::vector<MirValue> args;
        std::vector<MirTemporaryDrop> postFormatDrops;
        for (const auto& part : fstring->parts) {
            if (part.expr) {
                const MirValue value = lowerExpr(sema, part.expr.get(), context, blockIndex);
                if (value.terminates) {
                    return value;
                }
                for (const auto& owner : value.borrowedOwners) {
                    appendUniqueTemporaryDrop(postFormatDrops, owner);
                }
                const ResolvedType* partType = sema.lookupExprType(part.expr.get());
                if (partType && partType->name != "Arena" && partType->name != "Pool" &&
                    hasOwnedTupleField(*partType) && !value.projectionBorrow &&
                    !sema.isPlaceExpression(part.expr.get())) {
                    appendUniqueTemporaryDrop(
                        postFormatDrops,
                        MirTemporaryDrop{value.text, partType->describeQualified(),
                                         value.bindingKey});
                }
                args.push_back(value);
            } else if (!part.text.empty()) {
                args.push_back(MirValue{quoted(part.text), "Str", false});
            }
        }
        const std::string type = exprType(sema, expr);
        const std::string result = context.tempName();
        MirCallInst format{
            result, "fstring.format", std::move(args), type,
            std::optional<std::string>{"FString.format"},
            std::nullopt, std::nullopt, std::string{}, std::nullopt, {}, false};
        // Interpolation reads each value (allowed while a ref mut
        // borrow of it is live); it never consumes the owner.
        format.argParamKinds.assign(
            format.args.size(), MirPlaceKind::Plain);
        appendInst(context, blockIndex, std::move(format));
        for (auto it = postFormatDrops.rbegin(); it != postFormatDrops.rend(); ++it) {
            appendInst(context, blockIndex, MirDropInst{it->name, it->type, it->bindingKey});
        }
        MirValue value{result, type, false};
        value.placeKind = MirPlaceKind::Owned;
        return value;
    }

    // Dispatch above is exhaustive over the expression kinds sema
    // accepts. Reaching here means a node kind was added without
    // its MIR lowering; fail loudly as a compiler bug instead of
    // flowing a placeholder "<expr>" value into the program.
    throwMirInternal(expr ? expr->span : SourceSpan{}, "expression");
}

} // namespace mir_detail

} // namespace claw::frontend
