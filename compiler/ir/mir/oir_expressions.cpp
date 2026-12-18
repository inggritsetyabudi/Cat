#include "ir/mir/oir_internal.h"

#include <algorithm>
#include <utility>

namespace claw::frontend {

using namespace oir_detail;

namespace oir_detail {

namespace {

// Lowers a `ref mut` projection place (`local.db.port`, `values[0]`)
// to explicit place-address instructions. The ordinary field/index
// lowering loads a copy, so a borrow of that copy would write through
// to a spill instead of the owner. Returns nullopt for non-places,
// which keep the existing lowering.
std::optional<OirValue> lowerRefMutPlace(
    const SemanticAnalyzer& sema,
    const Expr* expr,
    const std::string& viewType,
    FunctionLoweringContext& context,
    size_t& blockIndex) {
    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        const std::string objectViewType =
            "ref mut " + exprType(sema, member->object.get());
        std::optional<OirValue> object;
        if (dynamic_cast<const IdentExpr*>(member->object.get())) {
            object = lowerExpr(sema, member->object.get(), context, blockIndex);
        } else {
            object = lowerRefMutPlace(
                sema, member->object.get(), objectViewType, context, blockIndex);
        }
        if (!object.has_value() || object->terminates) {
            return object;
        }
        const std::string result = context.tempName();
        appendInst(context, blockIndex, OirFieldInst{
            result, *object, member->member, viewType, true});
        return OirValue{result, viewType, false};
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        const std::string objectViewType =
            "ref mut " + exprType(sema, index->object.get());
        std::optional<OirValue> object;
        if (dynamic_cast<const IdentExpr*>(index->object.get())) {
            object = lowerExpr(sema, index->object.get(), context, blockIndex);
        } else {
            object = lowerRefMutPlace(
                sema, index->object.get(), objectViewType, context, blockIndex);
        }
        if (!object.has_value() || object->terminates) {
            return object;
        }
        const OirValue indexValue = lowerExpr(sema, index->index.get(), context, blockIndex);
        if (indexValue.terminates) {
            return indexValue;
        }
        const std::string result = context.tempName();
        appendInst(context, blockIndex, OirIndexInst{
            result, *object, indexValue, viewType, true});
        return OirValue{result, viewType, false};
    }
    return std::nullopt;
}

} // namespace

OirValue lowerExpr(
    const SemanticAnalyzer& sema,
    const Expr* expr,
    FunctionLoweringContext& context,
    size_t& blockIndex) {
    if (!expr) {
        return OirValue{"unit", "Unit", true};
    }

    if (auto* value = dynamic_cast<const IntExpr*>(expr)) {
        return OirValue{value->value, exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const CharExpr*>(expr)) {
        return OirValue{std::to_string(value->value), exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const FloatExpr*>(expr)) {
        return OirValue{value->value, exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const StringExpr*>(expr)) {
        return OirValue{quoted(value->value), exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const BoolExpr*>(expr)) {
        return OirValue{value->value ? "true" : "false", exprType(sema, expr), false};
    }
    if (auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        if (tuple->elements.empty()) {
            return OirValue{"unit", "Unit", true};
        }
        const std::string type = exprType(sema, expr);
        const std::string result = context.tempName();
        appendInst(context, blockIndex, OirBindingInst{false, result, type, std::nullopt});
        const OirValue object{result, type, false};
        for (size_t i = 0; i < tuple->elements.size(); ++i) {
            const OirValue element = lowerExpr(sema, tuple->elements[i].get(), context, blockIndex);
            if (element.terminates) {
                return element;
            }
            if (element.isUnit || element.type == "Unit") {
                continue;
            }
            appendInst(context, blockIndex, OirStoreFieldInst{object, std::to_string(i), element});
        }
        return object;
    }
    if (auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        const std::string type = exprType(sema, expr);
        const std::string result = context.tempName();
        appendInst(context, blockIndex, OirBindingInst{false, result, type, std::nullopt});
        const OirValue object{result, type, false};
        for (size_t i = 0; i < array->elements.size(); ++i) {
            const OirValue element = lowerExpr(sema, array->elements[i].get(), context, blockIndex);
            if (element.terminates) {
                return element;
            }
            appendInst(context, blockIndex, OirStoreFieldInst{object, std::to_string(i), element});
        }
        return object;
    }
    if (auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        const OirValue condition = lowerExpr(sema, ifExpr->condition.get(), context, blockIndex);
        if (condition.terminates) {
            return condition;
        }
        const std::string type = exprType(sema, expr);
        const bool hasResult = type != "Unit" && type != "Never" && type != "<unknown>";
        const std::string result = hasResult ? context.tempName() : std::string{};
        if (hasResult) {
            appendInst(context, blockIndex, OirBindingInst{true, result, type, std::nullopt});
        }

        const std::string thenLabel = context.blockName("if_then");
        const std::string elseLabel = ifExpr->elseBlock ? context.blockName("if_else") : std::string{};
        const bool thenTerminates = context.emitter->blockDefinitelyTerminates(ifExpr->thenBlock.get());
        const bool elseTerminates = ifExpr->elseBlock && context.emitter->blockDefinitelyTerminates(ifExpr->elseBlock.get());
        const bool needsJoin = !ifExpr->elseBlock || !thenTerminates || !elseTerminates;
        const std::string joinLabel = needsJoin ? context.blockName("if_join") : std::string{};
        appendInst(context, blockIndex, OirBranchInst{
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
            return OirValue{"unit", type, true, true};
        }
        blockIndex = context.addBlock(joinLabel);
        return hasResult ? OirValue{result, type, false} : OirValue{"unit", "Unit", true};
    }
    if (auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
        const OirValue value = lowerExpr(sema, pickExpr->value.get(), context, blockIndex);
        if (value.terminates) {
            return value;
        }
        const std::string type = exprType(sema, expr);
        const bool hasResult = type != "Unit" && type != "Never" && type != "<unknown>";
        const std::string result = hasResult ? context.tempName() : std::string{};
        if (hasResult) {
            appendInst(context, blockIndex, OirBindingInst{true, result, type, std::nullopt});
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
            appendInst(context, blockIndex, OirGotoInst{branchLabel});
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
                return OirValue{"unit", type, true, true};
            }
            blockIndex = context.addBlock(joinLabel);
            return hasResult ? OirValue{result, type, false} : OirValue{"unit", "Unit", true};
        }
        if (pickedType && pickedType->name == "Tuple") {
            if (pickExpr->branches.empty()) {
                return OirValue{"unit", type, true, true};
            }
            const auto& branch = pickExpr->branches.front();
            if (branch.tuplePattern) {
                lowerTuplePickPattern(branch.tuplePattern.get(), value, *pickedType, context, blockIndex);
            }

            const bool needsJoin = !context.emitter->blockDefinitelyTerminates(branch.body.get());
            const std::string branchLabel = context.blockName("pick_tuple");
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            appendInst(context, blockIndex, OirGotoInst{branchLabel});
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
                return OirValue{"unit", type, true, true};
            }
            blockIndex = context.addBlock(joinLabel);
            return hasResult ? OirValue{result, type, false} : OirValue{"unit", "Unit", true};
        }

        const bool needsJoin = std::any_of(pickExpr->branches.begin(), pickExpr->branches.end(), [&](const PickBranch& branch) {
            return !context.emitter->blockDefinitelyTerminates(branch.body.get());
        });
        const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
        std::vector<OirPickCase> cases;
        cases.reserve(pickExpr->branches.size());
        for (const auto& branch : pickExpr->branches) {
            cases.push_back(OirPickCase{branch.tag, branch.bindings, context.blockName("pick_" + branch.tag), branch.bindingKeys});
        }
        appendInst(context, blockIndex, OirPickInst{value, cases});
        bool anyBranchContinues = false;
        for (size_t i = 0; i < pickExpr->branches.size(); ++i) {
            anyBranchContinues = lowerValueBlock(
                sema, context.ownership, pickExpr->branches[i].body.get(), cases[i].targetLabel,
                needsJoin ? joinLabel : std::string{}, result, hasResult, context, *context.emitter) || anyBranchContinues;
        }

        if (!anyBranchContinues) {
            return OirValue{"unit", type, true, true};
        }
        blockIndex = context.addBlock(joinLabel);
        return hasResult ? OirValue{result, type, false} : OirValue{"unit", "Unit", true};
    }
    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        if (const auto ctorIt = sema.result().choiceConstructors.find(ident);
            ctorIt != sema.result().choiceConstructors.end()) {
            const std::string result = context.tempName();
            appendInst(context, blockIndex, OirChoiceMakeInst{
                result,
                ctorIt->second.resultType.describe(),
                ctorIt->second.variantName,
                {}});
            return OirValue{result, exprType(sema, expr), false};
        }
        return OirValue{ident->name, exprType(sema, expr), false, false, ident->backendBindingKey};
    }
    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        const OirValue object = lowerExpr(sema, member->object.get(), context, blockIndex);
        if (object.terminates) {
            return object;
        }
        const std::string type = exprType(sema, expr);
        const ResolvedType* resultResolvedType = sema.lookupExprType(expr);
        const ResolvedType* objectResolvedType = sema.lookupExprType(member->object.get());
        std::vector<OirTemporaryDrop> borrowedOwners = object.borrowedOwners;
        if (objectResolvedType && objectResolvedType->name != "Arena" &&
            hasOwnedTupleField(*objectResolvedType) && !sema.isPlaceExpression(member->object.get())) {
            appendUniqueTemporaryDrop(
                borrowedOwners,
                OirTemporaryDrop{object.text, objectResolvedType->describe(), object.bindingKey});
        }
        if (type == "Unit") {
            appendTemporaryDrops(context, blockIndex, borrowedOwners);
            return OirValue{"unit", "Unit", true};
        }
        const std::string result = context.tempName();
        appendInst(context, blockIndex, OirFieldInst{result, object, member->member, type});
        if (resultResolvedType && hasBorrowedStorage(*resultResolvedType)) {
            OirValue resultValue{result, type, false};
            resultValue.borrowedOwners = std::move(borrowedOwners);
            return resultValue;
        }
        appendTemporaryDrops(context, blockIndex, borrowedOwners);
        return OirValue{result, type, false};
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        const OirValue object = lowerExpr(sema, index->object.get(), context, blockIndex);
        if (object.terminates) {
            return object;
        }
        const OirValue indexValue = lowerExpr(sema, index->index.get(), context, blockIndex);
        if (indexValue.terminates) {
            return indexValue;
        }
        const std::string result = context.tempName();
        const std::string type = exprType(sema, expr);
        const ResolvedType* objectResolvedType = sema.lookupExprType(index->object.get());
        const ResolvedType* resultResolvedType = sema.lookupExprType(expr);
        std::vector<OirTemporaryDrop> borrowedOwners = object.borrowedOwners;
        for (const auto& owner : indexValue.borrowedOwners) {
            appendUniqueTemporaryDrop(borrowedOwners, owner);
        }
        if (objectResolvedType && objectResolvedType->name != "Arena" && hasOwnedTupleField(*objectResolvedType) &&
            !sema.isPlaceExpression(index->object.get())) {
            appendUniqueTemporaryDrop(borrowedOwners, OirTemporaryDrop{object.text, objectResolvedType->describe(), object.bindingKey});
        }
        appendInst(context, blockIndex, OirIndexInst{result, object, indexValue, type});
        if (resultResolvedType && hasBorrowedStorage(*resultResolvedType)) {
            OirValue resultValue{result, type, false};
            resultValue.borrowedOwners = std::move(borrowedOwners);
            return resultValue;
        }
        appendTemporaryDrops(context, blockIndex, borrowedOwners);
        return OirValue{result, type, false};
    }
    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        if (borrow->isMutable) {
            if (auto place = lowerRefMutPlace(
                    sema, borrow->target.get(), exprType(sema, expr), context, blockIndex);
                place.has_value()) {
                return *place;
            }
        }
        OirValue lowered = lowerExpr(sema, borrow->target.get(), context, blockIndex);
        lowered.type = exprType(sema, expr);
        const ResolvedType* targetType = sema.lookupExprType(borrow->target.get());
        if (targetType && targetType->name != "Arena" && hasOwnedTupleField(*targetType) &&
            !sema.isPlaceExpression(borrow->target.get())) {
            appendUniqueTemporaryDrop(
                lowered.borrowedOwners,
                OirTemporaryDrop{lowered.text, targetType->describe(), lowered.bindingKey});
        }
        return lowered;
    }
    if (auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
        const OirValue operand = lowerExpr(sema, unary->operand.get(), context, blockIndex);
        if (operand.terminates) {
            return operand;
        }
        const std::string result = context.tempName();
        const std::string type = exprType(sema, expr);
        appendInst(context, blockIndex, OirUnaryInst{result, unary->op, operand, type});
        appendTemporaryDrops(context, blockIndex, operand.borrowedOwners);
        return OirValue{result, type, false};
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
        std::string leftTypeName = exprType(sema, binary->left.get());
        std::string fullMethodName = leftTypeName + "." + opMethod;

        if (binary->op == "and" || binary->op == "or") {
            const OirValue left = lowerExpr(sema, binary->left.get(), context, blockIndex);
            if (left.terminates) {
                return left;
            }
            const std::string result = context.tempName();
            appendInst(context, blockIndex, OirBindingInst{true, result, "Bool", std::nullopt});

            const std::string rightLabel = context.blockName("logic_rhs");
            const std::string shortLabel = context.blockName("logic_short");
            const std::string mergeLabel = context.blockName("logic_merge");
            const std::string trueLabel = binary->op == "and" ? rightLabel : shortLabel;
            const std::string falseLabel = binary->op == "and" ? shortLabel : rightLabel;
            appendInst(context, blockIndex, OirBranchInst{left, trueLabel, falseLabel});

            const size_t rightIndex = context.addBlock(rightLabel);
            const size_t shortIndex = context.addBlock(shortLabel);
            const size_t mergeIndex = context.addBlock(mergeLabel);
            appendInst(context, shortIndex, OirStoreInst{result, OirValue{binary->op == "or" ? "true" : "false", "Bool", false}});
            appendInst(context, shortIndex, OirGotoInst{mergeLabel});

            size_t rightBlockIndex = rightIndex;
            const OirValue right = lowerExpr(sema, binary->right.get(), context, rightBlockIndex);
            if (!right.terminates) {
                appendInst(context, rightBlockIndex, OirStoreInst{result, right});
                appendInst(context, rightBlockIndex, OirGotoInst{mergeLabel});
            }
            blockIndex = mergeIndex;
            return OirValue{result, "Bool", false};
        }

        if (!opMethod.empty() && sema.lookupFunctionSignature(fullMethodName)) {
            const OirValue left = lowerExpr(sema, binary->left.get(), context, blockIndex);
            if (left.terminates) {
                return left;
            }
            const OirValue right = lowerExpr(sema, binary->right.get(), context, blockIndex);
            if (right.terminates) {
                return right;
            }
            const std::string result = context.tempName();
            const std::string type = exprType(sema, expr);
            std::vector<OirValue> args{left, right};
            appendInst(context, blockIndex, OirCallInst{result, fullMethodName, std::move(args), type});
            std::vector<OirTemporaryDrop> borrowedOwners = left.borrowedOwners;
            for (const auto& owner : right.borrowedOwners) {
                appendUniqueTemporaryDrop(borrowedOwners, owner);
            }
            const ResolvedType* resultResolvedType = sema.lookupExprType(expr);
            if (resultResolvedType && hasBorrowedStorage(*resultResolvedType)) {
                OirValue resultValue{result, type, false};
                resultValue.borrowedOwners = std::move(borrowedOwners);
                return resultValue;
            }
            appendTemporaryDrops(context, blockIndex, borrowedOwners);
            return OirValue{result, type, false};
        }

        const OirValue left = lowerExpr(sema, binary->left.get(), context, blockIndex);
        if (left.terminates) {
            return left;
        }
        const OirValue right = lowerExpr(sema, binary->right.get(), context, blockIndex);
        if (right.terminates) {
            return right;
        }
        const std::string result = context.tempName();
        const std::string type = exprType(sema, expr);
        appendInst(context, blockIndex, OirBinaryInst{result, binaryOpName(binary->op), left, right, type});
        std::vector<OirTemporaryDrop> borrowedOwners = left.borrowedOwners;
        for (const auto& owner : right.borrowedOwners) {
            appendUniqueTemporaryDrop(borrowedOwners, owner);
        }
        const ResolvedType* resultResolvedType = sema.lookupExprType(expr);
        if (resultResolvedType && hasBorrowedStorage(*resultResolvedType)) {
            OirValue resultValue{result, type, false};
            resultValue.borrowedOwners = std::move(borrowedOwners);
            return resultValue;
        }
        appendTemporaryDrops(context, blockIndex, borrowedOwners);
        return OirValue{result, type, false};
    }
    if (auto* shapeInit = dynamic_cast<const ShapeInitExpr*>(expr)) {
        const std::string type = exprType(sema, expr);
        const std::string result = context.tempName();
        appendInst(context, blockIndex, OirBindingInst{false, result, type, std::nullopt});
        const OirValue object{result, type, false};
        for (const auto& field : shapeInit->fields) {
            const OirValue fieldValue = lowerExpr(sema, field.value.get(), context, blockIndex);
            if (fieldValue.terminates) {
                return fieldValue;
            }
            appendInst(context, blockIndex, OirStoreFieldInst{object, field.name, fieldValue});
        }
        return object;
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        if (const auto ctorIt = sema.result().choiceConstructors.find(call);
            ctorIt != sema.result().choiceConstructors.end()) {
            std::vector<OirValue> payloads;
            payloads.reserve(call->args.size());
            for (const auto& arg : call->args) {
                OirValue payload = lowerExpr(sema, arg.get(), context, blockIndex);
                if (payload.terminates) {
                    return payload;
                }
                payloads.push_back(std::move(payload));
            }

            const std::string result = context.tempName();
            appendInst(context, blockIndex, OirChoiceMakeInst{
                result,
                ctorIt->second.resultType.describe(),
                ctorIt->second.variantName,
                std::move(payloads)});
            return OirValue{result, exprType(sema, expr), false};
        }

        const auto callBuiltinTag = builtinCallTag(sema, call);
        std::string callee;
        std::vector<OirValue> args;
        std::optional<OirValue> builtinReceiver;
        std::optional<OirValue> methodReceiver;
        const Expr* methodReceiverExpr = nullptr;
        const ResolvedType* methodReceiverType = nullptr;
        std::optional<MethodSignature> methodSignature;
        if (auto* memberCallee = dynamic_cast<const MemberExpr*>(call->callee.get())) {
            methodSignature = sema.lookupMethodSignature(call->callee.get());
            if (methodSignature.has_value()) {
                methodReceiverExpr = memberCallee->object.get();
                methodReceiverType = sema.lookupExprType(methodReceiverExpr);
                const OirValue receiver = lowerExpr(sema, memberCallee->object.get(), context, blockIndex);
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
        const bool callResultCarriesBorrowedStorage =
            callResultResolvedType && hasBorrowedStorage(*callResultResolvedType);
        std::vector<OirTemporaryDrop> postCallDrops;
        std::vector<OirTemporaryDrop> receiverPostCallDrops;
        std::vector<OirTemporaryDrop> returnedBorrowOwners;
        const bool returnsBorrowFromReceiver = methodSignature.has_value() && callResultCarriesBorrowedStorage &&
            methodReturnsBorrowFromReceiver(*methodSignature);
        if (methodReceiver.has_value() && methodReceiverExpr && methodReceiverType) {
            if (returnsBorrowFromReceiver) {
                for (const auto& owner : methodReceiver->borrowedOwners) {
                    appendUniqueTemporaryDrop(returnedBorrowOwners, owner);
                }
                if (methodReceiverType->name != "Arena" && hasOwnedTupleField(*methodReceiverType) &&
                    !sema.isPlaceExpression(methodReceiverExpr)) {
                    appendUniqueTemporaryDrop(
                        returnedBorrowOwners,
                        OirTemporaryDrop{methodReceiver->text, methodReceiverType->describe(), methodReceiver->bindingKey});
                }
            } else {
                for (const auto& owner : methodReceiver->borrowedOwners) {
                    appendUniqueTemporaryDrop(receiverPostCallDrops, owner);
                }
                if (methodSignature.has_value() && methodSignature->receiverType.isView() &&
                    methodReceiverType->name != "Arena" && hasOwnedTupleField(*methodReceiverType) &&
                    !sema.isPlaceExpression(methodReceiverExpr)) {
                    appendUniqueTemporaryDrop(
                        receiverPostCallDrops,
                        OirTemporaryDrop{methodReceiver->text, methodReceiverType->describe(), methodReceiver->bindingKey});
                }
            }
        }

        args.reserve(args.size() + call->args.size());
        for (size_t i = 0; i < call->args.size(); ++i) {
            const Expr* argumentExpr = call->args[i].get();
            OirValue loweredArg = lowerExpr(sema, argumentExpr, context, blockIndex);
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
                i);
            if (returnsBorrowFromArg && callResultCarriesBorrowedStorage) {
                for (const auto& owner : loweredArg.borrowedOwners) {
                    appendUniqueTemporaryDrop(returnedBorrowOwners, owner);
                }
                if (argumentType && argumentType->name != "Arena" && hasOwnedTupleField(*argumentType) &&
                    !sema.isPlaceExpression(argumentExpr)) {
                    appendUniqueTemporaryDrop(
                        returnedBorrowOwners,
                        OirTemporaryDrop{loweredArg.text, argumentType->describe(), loweredArg.bindingKey});
                }
            } else {
                for (const auto& owner : loweredArg.borrowedOwners) {
                    appendUniqueTemporaryDrop(postCallDrops, owner);
                }
                if (argumentType && argumentType->name != "Arena" && hasOwnedTupleField(*argumentType) &&
                    !sema.isPlaceExpression(argumentExpr) && !transfersArgument &&
                    (borrowedRuntimePrint || borrowedParameter)) {
                    appendUniqueTemporaryDrop(
                        postCallDrops,
                        OirTemporaryDrop{loweredArg.text, argumentType->describe(), loweredArg.bindingKey});
                }
            }
            args.push_back(std::move(loweredArg));
        }
        postCallDrops.insert(postCallDrops.begin(), receiverPostCallDrops.begin(), receiverPostCallDrops.end());
        const auto appendPostCallDrops = [&]() {
            for (auto it = postCallDrops.rbegin(); it != postCallDrops.rend(); ++it) {
                appendInst(context, blockIndex, OirDropInst{it->name, it->type, it->bindingKey});
            }
        };

        const std::string type = exprType(sema, expr);
        const auto callExternalInfo = externalCallInfo(sema, call, callee, type);
        if (type == "Unit") {
            appendInst(context, blockIndex, OirCallInst{
                std::nullopt, callee, std::move(args), type, callBuiltinTag, callExternalInfo, builtinReceiver});
            appendPostCallDrops();
            return OirValue{"unit", "Unit", true};
        }

        const std::string result = context.tempName();
        appendInst(context, blockIndex, OirCallInst{
            result, callee, std::move(args), type, callBuiltinTag, callExternalInfo, builtinReceiver});
        appendPostCallDrops();
        OirValue resultValue{result, type, false};
        resultValue.borrowedOwners = std::move(returnedBorrowOwners);
        return resultValue;
    }

    return OirValue{"<expr>", exprType(sema, expr), false};
}

} // namespace oir_detail

} // namespace claw::frontend
