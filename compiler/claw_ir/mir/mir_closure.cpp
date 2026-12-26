#include "claw_ir/mir/mir_internal.h"

#include <unordered_set>
#include <utility>

namespace claw::frontend {

using namespace mir_detail;

namespace {

// Scalar capture spellings admitted natively; anything else still
// outlines so admission can reject it by name with the real type.
bool isScalarSpelling(const std::string& type) {
    static const std::unordered_set<std::string> scalars = {
        "Bool", "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
        "Float32", "Float64"};
    return scalars.contains(type);
}

bool isPlainSpelling(const std::string& type) {
    // A view capture (`Str`, `ref T`) copies the view bits
    // into the environment; the capture binding itself is
    // not consumed, exactly as the frontend treats it, so
    // the move dataflow must not mark it moved.
    return isScalarSpelling(type) || type == "Unit" || type == "Str" ||
        type.rfind("ref ", 0) == 0 ||
        type.rfind("ref mut ", 0) == 0 ||
        type.rfind("ref[", 0) == 0 ||
        type.rfind("ref mut[", 0) == 0 ||
        type.rfind("Id[", 0) == 0 || type.rfind("Range[", 0) == 0;
}

std::string captureIdentity(const ClosureCapture& capture) {
    return capture.bindingKey.empty() ? capture.name : capture.bindingKey;
}

} // namespace

namespace mir_detail {

MirValue lowerClosureExpr(
    const SemanticAnalyzer& sema,
    const ClosureExpr* closure,
    FunctionLoweringContext& context,
    size_t& blockIndex) {
    const std::string outlinedName =
        context.emitter->outlineClosure(closure, context.function.moduleName);
    std::vector<MirValue> args;
    args.reserve(closure->captures.size());
    for (const ClosureCapture& capture : closure->captures) {
        // A mutated move capture is spelled `ref mut T`: the
        // outlined body writes through the environment slot, and
        // admission/builder read the mutation from this spelling.
        const bool mutated = closure->isMove && capture.isMutated;
        MirValue arg{
            capture.name,
            mutated ? "ref mut " + capture.type : capture.type,
            false, false, capture.bindingKey};
        arg.mutatedCapture = mutated;
        arg.placeKind = isPlainSpelling(capture.type)
            ? MirPlaceKind::Plain
            : MirPlaceKind::Owned;
        if (closure->isMove && arg.placeKind == MirPlaceKind::Owned) {
            arg.useKind = MirUseKind::Move;
        } else if (!closure->isMove) {
            arg.useKind = MirUseKind::Borrow;
        }
        args.push_back(std::move(arg));
    }
    const std::string type = exprType(sema, closure);
    const std::string result = context.tempName();
    // Move captures leave their bindings here.
    appendDropFlagClears(context, blockIndex, closure);
    MirCallInst create{
        result, outlinedName, std::move(args), type,
        std::optional<std::string>{
            closure->isMove ? "Closure.create_move" : "Closure.create"},
        std::nullopt, std::nullopt,
        context.function.moduleName + "::" + outlinedName,
        std::nullopt, {}, false};
    for (const MirValue& capture : create.args) {
        create.argParamKinds.push_back(
            capture.useKind == MirUseKind::Move
                ? MirPlaceKind::Owned
                : capture.useKind == MirUseKind::Borrow
                      ? MirPlaceKind::Ref
                      : MirPlaceKind::Plain);
    }
    appendInst(context, blockIndex, std::move(create));
    MirValue value{result, type, false};
    value.placeKind = mirPlaceKind(sema.lookupExprType(closure));
    return value;
}

} // namespace mir_detail

std::string MirEmitter::outlineClosure(
    const ClosureExpr* closure, std::string_view moduleName) const {
    const std::string name = "closure#" + std::to_string(nextClosureId++);
    FunctionLoweringContext context{sema, ownership};
    context.emitter = this;
    context.isOutlinedClosure = true;
    context.function.name = name;
    context.function.moduleName = std::string(moduleName);
    context.function.linkage = localLinkInfo(moduleName, name, false);
    context.function.spanLine = closure->span.line;
    context.function.spanColumn = closure->span.column;
    context.currentSpan = IrSpan{closure->span.line, closure->span.column};

    const ResolvedType* closureType = sema.lookupExprType(closure);
    // Captures first: read-only captures arrive by value from the
    // environment; a mutated move capture arrives as `ref mut T`
    // pointing at its environment slot so assignments persist
    // across calls. The parameter identity is the captured
    // binding's key, matching the identifiers in the body.
    for (const ClosureCapture& capture : closure->captures) {
        const bool mutated = closure->isMove && capture.isMutated;
        if (mutated) {
            context.mutatedCaptureIdentities.insert(captureIdentity(capture));
        }
        MirParam param;
        param.name = capture.name;
        param.type = mutated ? "ref mut " + capture.type : capture.type;
        param.passKind = mutated
            ? AbiPassKind::Borrow
            : (isScalarSpelling(capture.type) ? AbiPassKind::Scalar
                                              : AbiPassKind::Direct);
        param.placeKind = isPlainSpelling(capture.type)
            ? MirPlaceKind::Plain
            : MirPlaceKind::Owned;
        param.bindingKey = capture.bindingKey;
        param.mutatedCapture = mutated;
        context.function.params.push_back(std::move(param));
    }
    for (size_t i = 0; i < closure->params.size(); ++i) {
        const ResolvedType paramType =
            closureType && i + 1 < closureType->params.size()
                ? closureType->params[i]
                : makeUnknownType();
        const auto layout =
            computeTypeLayout(paramType, sema.result(), sema.targetSpec());
        MirParam param;
        param.name = closure->params[i].name;
        param.type = paramType.describeQualified();
        param.passKind = layout.has_value() ? layout->passKind
                                            : AbiPassKind::Unknown;
        param.placeKind = mirPlaceKind(&paramType);
        param.bindingKey = closure->params[i].backendBindingKey;
        context.function.params.push_back(std::move(param));
    }
    const ResolvedType returnType =
        closureType && closureType->params.size() > closure->params.size()
            ? closureType->params.back()
            : makeUnknownType();
    context.function.returnType = returnType.describeQualified();
    const auto returnLayout =
        computeTypeLayout(returnType, sema.result(), sema.targetSpec());
    context.function.returnPassKind = returnLayout.has_value()
        ? returnLayout->passKind
        : AbiPassKind::Unknown;

    size_t currentBlockIndex = context.addBlock("entry");
    if (closure->bodyExpr) {
        MirValue value =
            lowerExpr(sema, closure->bodyExpr.get(), context, currentBlockIndex);
        if (!value.terminates) {
            if (returnType.name == "Unit" && !value.isUnit) {
                appendInst(context, currentBlockIndex, MirDiscardInst{value});
                appendTemporaryDrops(
                    context, currentBlockIndex, value.borrowedOwners);
                value = MirValue{"unit", "Unit", true};
            }
            MirReturnInst returnInst{value};
            returnInst.plainCopyOut =
                plainCopyOutReturn(sema, context, closure->bodyExpr.get());
            appendInst(context, currentBlockIndex, std::move(returnInst));
        }
    } else if (closure->bodyBlock) {
        // Block body lowers like a function body: statements, an
        // implicit tail expression as the return value, and the
        // ownership drops scheduled at the block end (locals and
        // owned parameters; captures drop with the closure value).
        const BlockStmt* body = closure->bodyBlock.get();
        const ExprStmt* implicitTailExpr = nullptr;
        if (!body->statements.empty()) {
            auto* candidate =
                dynamic_cast<const ExprStmt*>(body->statements.back().get());
            const auto* candidateType = candidate && candidate->expr
                ? sema.lookupExprType(candidate->expr.get())
                : nullptr;
            const bool isUnitControlStatement = candidateType &&
                candidateType->name == "Unit" && candidate &&
                (dynamic_cast<const IfExpr*>(candidate->expr.get()) ||
                 dynamic_cast<const PickExpr*>(candidate->expr.get()));
            if (!isUnitControlStatement) {
                implicitTailExpr = candidate;
            }
        }
        std::optional<size_t> blockIndex = currentBlockIndex;
        for (const auto& stmt : body->statements) {
            if (!blockIndex.has_value()) {
                break;
            }
            if (implicitTailExpr && stmt.get() == implicitTailExpr) {
                const MirValue value = implicitTailExpr->expr
                    ? lowerExpr(
                          sema, implicitTailExpr->expr.get(), context,
                          *blockIndex)
                    : MirValue{"unit", "Unit", true};
                const auto* valueType = implicitTailExpr->expr
                    ? sema.lookupExprType(implicitTailExpr->expr.get())
                    : nullptr;
                if (valueType && valueType->name == "Never") {
                    blockIndex = std::nullopt;
                    break;
                }
                context.currentSpan = IrSpan{
                    implicitTailExpr->span.line, implicitTailExpr->span.column};
                appendDropInsts(
                    context, *blockIndex, dropsAtBlockEnd(ownership, body));
                MirReturnInst returnInst{value};
                returnInst.plainCopyOut = plainCopyOutReturn(
                    sema, context, implicitTailExpr->expr.get());
                appendInst(context, *blockIndex, std::move(returnInst));
                blockIndex = std::nullopt;
                break;
            }
            blockIndex =
                lowerStmt(sema, ownership, stmt.get(), context, *blockIndex, *this);
        }
        if (blockIndex.has_value()) {
            appendDropInsts(
                context, *blockIndex, dropsAtBlockEnd(ownership, body));
        }
    }

    outlinedClosures.push_back(std::move(context.function));
    return name;
}

} // namespace claw::frontend
