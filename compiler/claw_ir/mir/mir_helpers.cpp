#include "claw_ir/mir/mir_internal.h"

#include <algorithm>
#include <limits>
#include <unordered_set>
#include <utility>

namespace claw::frontend {

using namespace mir_detail;

namespace mir_detail {

std::string quoted(const std::string& text) {
    return '"' + text + '"';
}

namespace {

std::string stripRefSpelling(const std::string& type) {
    if (type.rfind("ref mut ", 0) == 0) return type.substr(8);
    if (type.rfind("ref ", 0) == 0) return type.substr(4);
    return type;
}

bool isIntegerTypeSpelling(const std::string& type) {
    const std::string base = stripRefSpelling(type);
    static const std::unordered_set<std::string> integers = {
        "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize"};
    return integers.contains(base);
}

} // namespace

OverflowCheck overflowCheckForBinary(const std::string& op, const std::string& type) {
    const bool arithmetic = op == "add" || op == "sub" || op == "mul" ||
        op == "div" || op == "rem" || op == "shift_left";
    return arithmetic && isIntegerTypeSpelling(type)
        ? OverflowCheck::Panic
        : OverflowCheck::None;
}

OverflowCheck overflowCheckForUnary(
    const std::string& op, const std::string& operandType, const std::string& resultType) {
    if (op == "-") {
        return isIntegerTypeSpelling(resultType) ? OverflowCheck::Panic
                                                 : OverflowCheck::None;
    }
    if (op.rfind("as:", 0) == 0) {
        // Integer-to-integer conversion panics when the value does
        // not fit the target (narrowing, or a sign change the target
        // cannot represent). Float-to-integer saturates by contract
        // and integer-to-float cannot overflow, so neither is tagged.
        const bool sourceInteger = isIntegerTypeSpelling(operandType) ||
            stripRefSpelling(operandType) == "Char";
        return sourceInteger && isIntegerTypeSpelling(resultType)
            ? OverflowCheck::Panic
            : OverflowCheck::None;
    }
    return OverflowCheck::None;
}

std::vector<MirModule> canonicalizeModuleOrder(std::vector<MirModule> modules, std::string_view entryModule) {
    std::stable_sort(modules.begin(), modules.end(), [&](const MirModule& left, const MirModule& right) {
        const bool leftIsEntry = left.name == entryModule;
        const bool rightIsEntry = right.name == entryModule;
        if (leftIsEntry != rightIsEntry) {
            return leftIsEntry;
        }
        return left.name < right.name;
    });
    return modules;
}

std::string exprType(const SemanticAnalyzer& sema, const Expr* expr) {
    const auto* type = sema.lookupExprType(expr);
    return type ? type->describeQualified() : std::string("<unknown>");
}

MirPlaceKind mirPlaceKind(const ResolvedType* type) {
    if (!type) {
        return MirPlaceKind::Unknown;
    }
    if (type->isView()) {
        return type->viewKind == "ref mut" ? MirPlaceKind::RefMut
                                        : MirPlaceKind::Ref;
    }
    // Borrow carriers copy without moving an owner: Span,
    // Maybe[ref T] for every T, Maybe[Span[T]],
    // Result[ref T, ArenaError], scoped view shapes, and a
    // generic aggregate instantiated with one of those
    // (`Box[Name[s]]`, `Maybe[Name[s]]`) -- recursively, any
    // aggregate part of which carries a borrow. An owned
    // container or cell holding such a part (Vec/Set/Map/
    // Queue/Arena/Pool/Anchor) is still an owned place: its
    // buffer moves and drops, and its element provenance is
    // recorded at production, not by the place kind. A
    // function value and an Id[T] handle are likewise not
    // carriers by type alone.
    const bool ownedContainer =
        type->name == "Vec" || type->name == "Set" ||
        type->name == "Map" || type->name == "Queue" ||
        type->name == "Arena" || type->name == "Pool" ||
        type->name == "Anchor" || type->name == "Fn" ||
        type->name == "Id";
    if (!ownedContainer &&
        (!type->scopeName.empty() || !type->viewScope.empty() ||
         type->name == "Span" ||
         std::any_of(
             type->params.begin(), type->params.end(),
             [](const ResolvedType& param) {
                 // Classify each parameter once: evaluating the
                 // recursive call per comparison made a nested
                 // generic type (`Wrap[Wrap[...]]`) cost 3^depth
                 // classifications in `claw check`.
                 const MirPlaceKind kind = mirPlaceKind(&param);
                 return kind == MirPlaceKind::Ref ||
                     kind == MirPlaceKind::RefMut ||
                     kind == MirPlaceKind::Carrier;
             }))) {
        return MirPlaceKind::Carrier;
    }
    if (type->isOwned()) {
        return MirPlaceKind::Owned;
    }
    if (type->isPlain()) {
        return MirPlaceKind::Plain;
    }
    return MirPlaceKind::Unknown;
}

const std::vector<DropAction>* dropsBeforeStmt(const OwnershipResult* ownership, const Stmt* stmt) {
    if (!ownership || !stmt) {
        return nullptr;
    }
    const auto it = ownership->dropsBeforeStmt.find(stmt);
    return it != ownership->dropsBeforeStmt.end() ? &it->second : nullptr;
}

const std::vector<DropAction>* dropsAtBlockEnd(const OwnershipResult* ownership, const BlockStmt* block) {
    if (!ownership || !block) {
        return nullptr;
    }
    const auto it = ownership->dropsAtBlockEnd.find(block);
    return it != ownership->dropsAtBlockEnd.end() ? &it->second : nullptr;
}

void appendDropFlagClears(
    FunctionLoweringContext& context, size_t blockIndex, const Expr* expr) {
    if (!context.ownership || !expr) {
        return;
    }
    const auto it = context.ownership->dropFlagClears.find(expr);
    if (it == context.ownership->dropFlagClears.end()) {
        return;
    }
    for (const DropFlagClear& clear : it->second) {
        appendInst(
            context, blockIndex,
            MirDropFlagInst{clear.name, clear.bindingKey, false});
    }
}

std::string tailSegment(std::string_view text) {
    const size_t pos = text.rfind('.');
    if (pos == std::string_view::npos) {
        return std::string(text);
    }
    return std::string(text.substr(pos + 1));
}

std::string receiverSegment(std::string_view text) {
    const size_t pos = text.rfind('.');
    if (pos == std::string_view::npos) {
        return {};
    }
    return std::string(text.substr(0, pos));
}

std::optional<MirExternalCallInfo> externalCallInfo(
    const SemanticAnalyzer& sema,
    const CallExpr* call,
    std::string_view callee,
    const std::string& type) {
    if (!call) {
        return std::nullopt;
    }

    if (const auto* signature = sema.lookupCallableSignature(call->callee.get())) {
        if (signature->externalInfo.has_value()) {
            const auto& info = *signature->externalInfo;
            return MirExternalCallInfo{
                info.dependencyRoot,
                info.abi.empty() ? std::string("claw") : info.abi,
                info.linkageName.empty() ? tailSegment(callee) : info.linkageName,
                false};
        }
    }

    if (type.rfind("opaque external result", 0) != 0) {
        return std::nullopt;
    }

    std::string dependencyRoot = receiverSegment(callee);
    std::string linkageName = tailSegment(callee);
    if (dependencyRoot.empty()) {
        dependencyRoot = linkageName;
    }
    return MirExternalCallInfo{dependencyRoot, "opaque", linkageName, true};
}

std::optional<std::string> builtinCallTag(const SemanticAnalyzer& sema, const CallExpr* call) {
    if (!call) {
        return std::nullopt;
    }

    // Generic instantiations and contract calls (PRD section 22
    // points 1-3) carry distinct tags so MIR/LIR track them and
    // admission can reject the staged lowering by name.
    if (sema.result().callInstantiations.contains(call)) {
        return std::string("Generic.call");
    }
    if (const auto methodSignature = sema.lookupMethodSignature(call->callee.get(), call->args.size());
        methodSignature.has_value()) {
        if (methodSignature->contractName == "Hash" ||
            methodSignature->contractName == "Equal") {
            // The key contracts tag exactly Hash.hash /
            // Equal.equal whether the implementation is builtin,
            // derived, or hand-written, so MIR/LIR and admission
            // track one operation per contract method.
            return methodSignature->contractName + "." + methodSignature->name;
        }
        if (methodSignature->contractName == "Default" &&
            (methodSignature->receiverType.name == "Set" ||
             methodSignature->receiverType.name == "Map" ||
             methodSignature->receiverType.name == "Queue")) {
            // Empty-collection construction tags by receiver
            // (Set.default / Map.default / Queue.default), not
            // as a generic Default contract call.
            return methodSignature->receiverType.name + ".default";
        }
        if ((methodSignature->contractName == "Show" ||
             methodSignature->contractName == "Default") &&
            (methodSignature->isBuiltin || methodSignature->isDerived)) {
            return methodSignature->contractName + "." + methodSignature->name;
        }
        if (methodSignature->isGenericImpl) {
            return std::string("Generic.method");
        }
        if (methodSignature->isBuiltin) {
            return methodSignature->receiverType.name + "." + methodSignature->name;
        }
    }

    // Safe integer conversion `x.to[T]()` (PRD section 22 point
    // 13): the callee is an index over the `to` member carrying
    // the target type name. The tag names both sides,
    // `<Source>.to[<Target>]`, so MIR/LIR track the conversion
    // and admission/builder range-check exactly that pair. Sema
    // has already proven both sides are integer types.
    if (const auto* index = dynamic_cast<const IndexExpr*>(call->callee.get())) {
        const auto* toMember = dynamic_cast<const MemberExpr*>(index->object.get());
        const auto* target = dynamic_cast<const IdentExpr*>(index->index.get());
        if (toMember && toMember->member == "to" && target &&
            !target->name.empty() && target->name.front() >= 'A' &&
            target->name.front() <= 'Z') {
            const ResolvedType* receiverType =
                sema.lookupExprType(toMember->object.get());
            if (receiverType && !receiverType->isUnknown()) {
                const std::string source = isIntegerLiteralType(*receiverType)
                    ? "Int32"
                    : receiverType->name;
                return source + ".to[" + target->name + "]";
            }
            return std::nullopt;
        }
    }

    auto* member = dynamic_cast<const MemberExpr*>(call->callee.get());
    if (!member) {
        return std::nullopt;
    }

    auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get());
    if (!objectIdent) {
        // Arena[T].new() / Pool[T, N].new(): the callee object is an
        // index expression over the Arena/Pool name carrying the
        // type arguments. Method calls tag from the receiver type
        // (Arena.alloc / Pool.alloc / ...), so MIR/LIR track the two
        // profiles distinctly even though the API is identical.
        if (auto* index = dynamic_cast<const IndexExpr*>(member->object.get())) {
            if (auto* base = dynamic_cast<const IdentExpr*>(index->object.get());
                base && (base->name == "Arena" || base->name == "Pool") &&
                member->member == "new") {
                return base->name + ".new";
            }
        }
        return std::nullopt;
    }

    if (objectIdent->name == "Anchor" && member->member == "new") {
        return std::string("Anchor.new");
    }

    if ((objectIdent->name == "Arena" || objectIdent->name == "Pool") &&
        member->member == "new") {
        return objectIdent->name + ".new";
    }

    if (objectIdent->name == "Char" && member->member == "from") {
        return std::string("Char.from");
    }

    return std::nullopt;
}

SymbolLinkInfo localLinkInfo(std::string_view moduleName, std::string_view name, bool isShared) {
    SymbolLinkInfo info;
    info.symbol = std::string(moduleName.empty() ? std::string_view("<unknown>") : moduleName) + "::" + std::string(name);
    info.abi = "claw";
    info.linkage = isShared ? LinkageKind::Shared : LinkageKind::Internal;
    info.ffiStable = false;
    return info;
}

void appendInst(FunctionLoweringContext& context, size_t blockIndex, MirInst inst) {
    // Single funnel: every MIR instruction is stamped with the span
    // of the AST node currently being lowered (SpanGuard), unless a
    // producer already set a more precise span.
    std::visit(
        [&](auto& value) {
            if (value.span.line == 0) {
                value.span = context.currentSpan;
            }
        },
        inst);
    context.function.blocks[blockIndex].insts.push_back(std::move(inst));
}

bool hasOwnedTupleField(const ResolvedType& type) {
    if (type.name == "Tuple") {
        return std::any_of(type.params.begin(), type.params.end(), hasOwnedTupleField);
    }
    return type.isOwned();
}

void stampBorrowRoot(
    MirValue& result, const MirValue& object, const std::string& segment) {
    result.borrowRootKey = object.bindingKey.empty()
        ? object.borrowRootKey
        : object.bindingKey;
    result.borrowRootName = !object.bindingKey.empty()
        ? object.text
        : (object.borrowRootName.empty() ? object.text
                                         : object.borrowRootName);
    result.borrowRootKind = object.bindingKey.empty()
        ? object.borrowRootKind
        : object.placeKind;
    result.borrowPath = object.borrowPath.empty()
        ? segment
        : object.borrowPath + "." + segment;
}

void stampBorrowPlaceKind(MirValue& result, const ResolvedType* type) {
    const MirPlaceKind kind = mirPlaceKind(type);
    if (kind == MirPlaceKind::Ref || kind == MirPlaceKind::RefMut ||
        kind == MirPlaceKind::Carrier) {
        result.placeKind = kind;
    }
}

bool plainCopyOutReturn(
    const SemanticAnalyzer& sema,
    const FunctionLoweringContext& context, const Expr* expr) {
    const ResolvedType* type = expr ? sema.lookupExprType(expr) : nullptr;
    if (!type) {
        return false;
    }
    ResolvedType peeled = *type;
    peeled.viewKind.clear();
    peeled.viewScope.clear();
    peeled.scopeName.clear();
    return sema.isPlainCopyType(peeled) &&
        peeled.describeQualified() == context.function.returnType;
}

bool hasBorrowedStorage(const ResolvedType& type) {
    if (type.isView() || !type.scopeName.empty() || !type.viewScope.empty() || type.name == "Span") {
        return true;
    }
    return std::any_of(type.params.begin(), type.params.end(), hasBorrowedStorage);
}

void appendUniqueTemporaryDrop(std::vector<MirTemporaryDrop>& drops, const MirTemporaryDrop& drop) {
    if (drop.name.empty()) {
        return;
    }
    const auto duplicate = std::find_if(drops.begin(), drops.end(), [&](const MirTemporaryDrop& candidate) {
        return candidate.name == drop.name && candidate.type == drop.type && candidate.bindingKey == drop.bindingKey;
    });
    if (duplicate == drops.end()) {
        drops.push_back(drop);
    }
}

void appendUniqueTemporaryDrop(std::vector<MirTemporaryDrop>& drops, const MirValue& value) {
    appendUniqueTemporaryDrop(drops, MirTemporaryDrop{value.text, value.type, value.bindingKey});
}

void appendTemporaryDrops(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::vector<MirTemporaryDrop>& drops) {
    for (auto it = drops.rbegin(); it != drops.rend(); ++it) {
        appendInst(context, blockIndex, MirDropInst{it->name, it->type, it->bindingKey});
    }
}

bool methodReturnsBorrowFromReceiver(const MethodSignature& method) {
    // A user method's view-return source index counts `self` as
    // parameter 0 (declaration analysis indexes fn->params,
    // receiver included), so source 0 is the receiver itself.
    // SIZE_MAX is a static/literal source: it borrows no owner,
    // so it is not a receiver borrow (lowering stamps it static).
    const bool selfSource = method.function.receiverType.has_value() &&
        (method.function.viewReturnSourceIncludes(0) ||
         (method.function.scopeReturnSourceParam.has_value() &&
          *method.function.scopeReturnSourceParam == 0));
    return method.viewReturnFromReceiver || selfSource;
}

bool callReturnsBorrowFromArgument(
    const FunctionSignature* signature,
    const MethodSignature* method,
    size_t argumentIndex) {
    // Same index space as above: for a self method, explicit
    // argument i is parameter i + 1. A builtin method's
    // viewReturnSourceArg already counts explicit arguments.
    const size_t sourceIndex =
        method && method->function.receiverType.has_value()
            ? argumentIndex + 1
            : argumentIndex;
    // Any source in the return may-set naming this
    // argument counts; the scope index counts explicit
    // arguments directly.
    return (signature &&
            (signature->viewReturnSourceIncludes(sourceIndex) ||
             (signature->scopeReturnSourceParam.has_value() && *signature->scopeReturnSourceParam == argumentIndex))) ||
        (method && method->viewReturnSourceArg.has_value() && *method->viewReturnSourceArg == argumentIndex);
}

bool callReturnsStaticBorrow(const FunctionSignature* signature) {
    // A proven empty may-set, or a conservative empty set
    // (no borrow-typed input exists for a safe body to
    // return a borrow of), borrows no owner.
    return signature &&
        (signature->viewReturnIsStatic() ||
         (signature->scopeReturnSourceParam.has_value() &&
          *signature->scopeReturnSourceParam ==
              std::numeric_limits<size_t>::max()));
}

void appendDropForValue(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::string& name,
    const ResolvedType& type,
    const std::string& bindingKey,
    bool conditional,
    bool afterConsume) {
    if (type.name == "Tuple" && conditional) {
        // One conditional drop of the whole tuple: splitting into
        // field drops would read fields out of storage that may
        // never have been initialized. The backend drop glue
        // recurses into the fields inside the flag branch.
        if (type.isOwned()) {
            appendInst(
                context, blockIndex,
                MirDropInst{name, type.describeQualified(), bindingKey, true});
        }
        return;
    }
    if (type.name == "Tuple") {
        for (size_t i = 0; i < type.params.size(); ++i) {
            const ResolvedType& fieldType = type.params[i];
            if (!hasOwnedTupleField(fieldType)) {
                continue;
            }
            const std::string fieldName = context.tempName();
            appendInst(
                context,
                blockIndex,
                MirFieldInst{
                    fieldName,
                    MirValue{name, type.describeQualified(), false, false, bindingKey, {}, mirPlaceKind(&type)},
                    std::to_string(i),
                    fieldType.describeQualified()});
            appendDropForValue(context, blockIndex, fieldName, fieldType);
        }
        return;
    }
    if (type.isOwned()) {
        appendInst(
            context, blockIndex,
            MirDropInst{name, type.describeQualified(), bindingKey, conditional,
                        afterConsume});
    }
}

void lowerTuplePickPattern(
    const PickPattern* pattern,
    const MirValue& tupleValue,
    const ResolvedType& tupleType,
    FunctionLoweringContext& context,
    size_t blockIndex) {
    if (!pattern || pattern->kind != PickPatternKind::Tuple || tupleType.name != "Tuple") {
        return;
    }

    for (size_t i = 0; i < pattern->elements.size() && i < tupleType.params.size(); ++i) {
        const PickPattern* element = pattern->elements[i].get();
        const ResolvedType& fieldType = tupleType.params[i];
        const std::string type = fieldType.describeQualified();
        if (!element || element->kind == PickPatternKind::Wildcard) {
            continue;
        }

        if (element->kind == PickPatternKind::Tuple) {
            const std::string fieldValueName = context.tempName();
            appendInst(
                context,
                blockIndex,
                MirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
            lowerTuplePickPattern(
                element,
                MirValue{fieldValueName, type, false},
                fieldType,
                context,
                blockIndex);
            continue;
        }

        if (fieldType.name == "Unit") {
            appendInst(
                context,
                blockIndex,
                MirBindingInst{
                    false,
                    element->name,
                    type,
                    MirValue{"unit", "Unit", true},
                    element->backendBindingKey});
            continue;
        }

        const std::string fieldValueName = context.tempName();
        appendInst(
            context,
            blockIndex,
            MirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
        appendInst(
                context,
                blockIndex,
                MirBindingInst{
                    false,
                    element->name,
                    type,
                    MirValue{fieldValueName, type, false},
                    element->backendBindingKey});
        if (fieldType.isOwned() && !fieldType.isView()) {
            appendInst(
                context, blockIndex,
                MirDropFlagInst{element->name, element->backendBindingKey, true});
        }
    }
}

void lowerTupleBindingPattern(
    const PickPattern* pattern,
    const MirValue& tupleValue,
    const ResolvedType& tupleType,
    FunctionLoweringContext& context,
    size_t blockIndex) {
    if (!pattern || pattern->kind != PickPatternKind::Tuple || tupleType.name != "Tuple") {
        return;
    }

    for (size_t i = 0; i < pattern->elements.size() && i < tupleType.params.size(); ++i) {
        const PickPattern* element = pattern->elements[i].get();
        const ResolvedType& fieldType = tupleType.params[i];
        const std::string type = fieldType.describeQualified();
        if (!element) {
            continue;
        }

        if (element->kind == PickPatternKind::Wildcard) {
            if (hasOwnedTupleField(fieldType)) {
                const std::string fieldValueName = context.tempName();
                appendInst(
                    context,
                    blockIndex,
                    MirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
                appendDropForValue(context, blockIndex, fieldValueName, fieldType);
            }
            continue;
        }

        if (element->kind == PickPatternKind::Tuple) {
            const std::string fieldValueName = context.tempName();
            appendInst(
                context,
                blockIndex,
                MirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
            lowerTupleBindingPattern(
                element,
                MirValue{fieldValueName, type, false},
                fieldType,
                context,
                blockIndex);
            continue;
        }

        if (fieldType.name == "Unit") {
            appendInst(
                context,
                blockIndex,
                MirBindingInst{
                    false,
                    element->name,
                    type,
                    MirValue{"unit", "Unit", true},
                    element->backendBindingKey});
            continue;
        }

        const std::string fieldValueName = context.tempName();
        appendInst(
            context,
            blockIndex,
            MirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
        appendInst(
            context,
            blockIndex,
            MirBindingInst{
                false,
                element->name,
                type,
                MirValue{fieldValueName, type, false},
                element->backendBindingKey,
                mirPlaceKind(&fieldType)});
        if (fieldType.isOwned() && !fieldType.isView()) {
            appendInst(
                context, blockIndex,
                MirDropFlagInst{element->name, element->backendBindingKey, true});
        }
    }
}



std::pair<std::vector<std::string>, std::vector<std::string>> flatPickCaseBindings(
    const PickBranch& branch) {
    std::vector<std::string> bindings;
    std::vector<std::string> bindingKeys;
    if (branch.pattern && branch.pattern->kind == PickPatternKind::Variant) {
        for (const auto& element : branch.pattern->elements) {
            if (element->kind == PickPatternKind::Binding) {
                bindings.push_back(element->name);
                bindingKeys.push_back(element->backendBindingKey);
            } else {
                bindings.push_back("_");
                bindingKeys.emplace_back();
            }
        }
        return {bindings, bindingKeys};
    }
    return {branch.bindings, branch.bindingKeys};
}

std::vector<MirPlaceKind> flatPickCaseBindingKinds(
    const SemanticAnalyzer& sema,
    const ResolvedType* pickedType,
    const PickBranch& branch) {
    const auto [bindings, bindingKeys] = flatPickCaseBindings(branch);
    std::vector<MirPlaceKind> kinds(
        bindings.size(), MirPlaceKind::Unknown);
    if (!pickedType) {
        return kinds;
    }
    const ChoiceInfo* choiceInfo = sema.lookupChoiceForType(*pickedType);
    if (!choiceInfo) {
        return kinds;
    }
    const auto variantIt = choiceInfo->variants.find(branch.tag);
    if (variantIt == choiceInfo->variants.end()) {
        return kinds;
    }
    const auto choiceBindings =
        buildTypeBindings(choiceInfo->typeParams, pickedType->params);
    for (size_t i = 0;
         i < kinds.size() && i < variantIt->second.payloadTypes.size();
         ++i) {
        const ResolvedType payloadType = substituteType(
            variantIt->second.payloadTypes[i], choiceBindings);
        // Under a borrowed scrutinee the binding is `ref payload`:
        // its place kind is Ref, so MIR provenance inheritance
        // guards the owner while the binding is live.
        const ResolvedType bindingType = pickedType->isView()
            ? sema.borrowedPickBindingType(payloadType)
            : payloadType;
        kinds[i] = mirPlaceKind(&bindingType);
    }
    return kinds;
}

std::vector<bool> flatPickCaseBindingBorrowed(
    const SemanticAnalyzer& sema,
    const ResolvedType* pickedType,
    const PickBranch& branch) {
    const auto [bindings, bindingKeys] = flatPickCaseBindings(branch);
    std::vector<bool> borrowed(bindings.size(), false);
    if (!pickedType || !pickedType->isView()) {
        return borrowed;
    }
    const ChoiceInfo* choiceInfo = sema.lookupChoiceForType(*pickedType);
    if (!choiceInfo) {
        return borrowed;
    }
    const auto variantIt = choiceInfo->variants.find(branch.tag);
    if (variantIt == choiceInfo->variants.end()) {
        return borrowed;
    }
    const auto choiceBindings =
        buildTypeBindings(choiceInfo->typeParams, pickedType->params);
    for (size_t i = 0;
         i < borrowed.size() && i < variantIt->second.payloadTypes.size();
         ++i) {
        const ResolvedType payloadType = substituteType(
            variantIt->second.payloadTypes[i], choiceBindings);
        borrowed[i] = sema.pickTypeContainsOwned(payloadType);
    }
    return borrowed;
}



bool pickTypeContainsOwned(const SemanticAnalyzer& sema, const ResolvedType& type) {
    // One predicate, owned by sema (see
    // SemanticAnalyzer::pickTypeContainsOwned): the binding type
    // sema assigns, the drop ownership schedules, and this
    // scrutinee-consumption stamp can never drift apart.
    return sema.pickTypeContainsOwned(type);
}

bool pickConsumesScrutinee(
    const SemanticAnalyzer& sema,
    const ResolvedType& pickedType,
    const std::vector<PickBranch>& branches) {
    if (pickedType.isView() || !pickTypeContainsOwned(sema, pickedType)) {
        return false;
    }
    if (sema.lookupChoiceForType(pickedType) != nullptr) {
        return true;
    }
    return std::any_of(
        branches.begin(), branches.end(),
        [](const PickBranch& branch) {
            return branch.tuplePattern != nullptr;
        });
}

bool pickBranchConsumesScrutinee(
    const SemanticAnalyzer& sema,
    const ResolvedType& pickedType,
    const std::vector<PickBranch>& branches, size_t branchIndex) {
    const PickPattern* pattern = branches[branchIndex].pattern.get();
    const ChoiceInfo* choiceInfo =
        sema.lookupChoiceForType(pickedType);
    if (!choiceInfo) {
        return true;
    }
    const auto choiceBindings =
        buildTypeBindings(choiceInfo->typeParams, pickedType.params);
    const auto variantConsumes = [&](const std::string& name) {
        const auto variantIt = choiceInfo->variants.find(name);
        if (variantIt == choiceInfo->variants.end()) {
            return true;
        }
        for (const ResolvedType& payload :
             variantIt->second.payloadTypes) {
            if (sema.pickTypeContainsOwned(
                    substituteType(payload, choiceBindings))) {
                return true;
            }
        }
        return false;
    };
    if (pattern && pattern->kind == PickPatternKind::Variant) {
        return variantConsumes(pattern->name);
    }
    if (pattern && pattern->kind == PickPatternKind::Wildcard) {
        // Mirror of the ownership rule: the wildcard
        // consumes only when a variant no earlier branch
        // covers carries owned storage.
        std::unordered_set<std::string> covered;
        for (size_t i = 0; i < branchIndex; ++i) {
            const PickPattern* earlier = branches[i].pattern.get();
            if (earlier &&
                earlier->kind == PickPatternKind::Variant) {
                covered.insert(earlier->name);
            }
        }
        for (const auto& [name, variant] : choiceInfo->variants) {
            (void)variant;
            if (!covered.contains(name) && variantConsumes(name)) {
                return true;
            }
        }
        return false;
    }
    return true;
}

bool pickPatternHasNested(const PickPattern* pattern, bool topLevel) {
    if (!pattern) {
        return false;
    }
    // A variant pattern below the top level, or a tuple pattern as a
    // variant payload, needs the decision tree. Tuple patterns nested
    // inside tuple patterns keep the existing recursive extraction.
    if (!topLevel && pattern->kind == PickPatternKind::Variant) {
        return true;
    }
    for (const auto& element : pattern->elements) {
        if (pattern->kind == PickPatternKind::Variant &&
            element->kind == PickPatternKind::Tuple) {
            return true;
        }
        if (pickPatternHasNested(element.get(), false)) {
            return true;
        }
    }
    return false;
}

namespace {

struct PickColumn {
    MirValue value;
    ResolvedType type;
    // Payload/field temporaries introduced by pattern compilation are
    // owned by the pattern: a wildcard over one drops it. The initial
    // scrutinee column is not, its owner is handled outside.
    bool ownedByPattern = false;
    // The column reads storage a borrowed scrutinee points into:
    // its type is already the binding type (`ref payload` for an
    // owned-containing payload), a wildcard over it drops
    // nothing, and nested splits keep binding by borrow.
    bool borrowed = false;
};

struct PendingBinding {
    std::string name;
    ResolvedType type;
    MirValue source;
    std::string bindingKey;
};

struct PickRow {
    std::vector<const PickPattern*> patterns;
    std::vector<PendingBinding> pending;
    size_t branchIndex = 0;
};

bool isWildcardLike(const PickPattern* pattern) {
    return !pattern || pattern->kind == PickPatternKind::Wildcard ||
        pattern->kind == PickPatternKind::Binding;
}

} // namespace

bool lowerPickDecisionTree(
    const SemanticAnalyzer& sema,
    FunctionLoweringContext& context,
    size_t blockIndex,
    const MirValue& value,
    const ResolvedType& pickedType,
    const std::vector<PickBranch>& branches,
    const std::function<bool(const BlockStmt* body, const std::string& label)>& lowerLeaf) {
    std::vector<PickRow> rows;
    for (size_t i = 0; i < branches.size(); ++i) {
        PickRow row;
        row.patterns.push_back(branches[i].pattern.get());
        row.branchIndex = i;
        rows.push_back(std::move(row));
    }
    // Ownership consumes the scrutinee when a choice payload owns
    // data, or when a tuple pattern branch destructures it; a
    // wildcard over such a scrutinee must drop it exactly once. A
    // lone wildcard over an owned tuple does not consume it.
    const bool scrutineeConsumed = !pickedType.isView() &&
        pickTypeContainsOwned(sema, pickedType) &&
        (sema.lookupChoiceForType(pickedType) != nullptr ||
         std::any_of(branches.begin(), branches.end(), [](const PickBranch& branch) {
             return branch.tuplePattern != nullptr;
         }));
    const std::vector<PickColumn> columns{PickColumn{
        value, pickedType, scrutineeConsumed, pickedType.isView()}};

    const std::function<bool(std::vector<PickRow>, std::vector<PickColumn>, size_t)> compile =
        [&](std::vector<PickRow> currentRows, std::vector<PickColumn> currentColumns,
            size_t currentBlock) -> bool {
        if (currentRows.empty()) {
            // Exhaustiveness is proven in semantic analysis; a missing
            // row here is unreachable. Fall through to the join via a
            // defect-free goto is impossible without a label, so mark
            // the path as terminating.
            return false;
        }
        const PickRow& first = currentRows.front();
        size_t splitColumn = currentColumns.size();
        for (size_t i = 0; i < currentColumns.size(); ++i) {
            const PickPattern* pattern = first.patterns[i];
            if (pattern && (pattern->kind == PickPatternKind::Variant ||
                            pattern->kind == PickPatternKind::Tuple)) {
                splitColumn = i;
                break;
            }
        }

        if (splitColumn == currentColumns.size()) {
            // Leaf: the first row matches everything that reaches here.
            const PickBranch& branch = branches[first.branchIndex];
            for (const auto& pending : first.pending) {
                MirBindingInst bindingInst{
                    false, pending.name, pending.type.describeQualified(),
                    pending.type.name == "Unit"
                        ? MirValue{"unit", "Unit", true}
                        : pending.source,
                    pending.bindingKey,
                    mirPlaceKind(&pending.type)};
                bindingInst.plainCopyOut =
                    context.sema.isPlainCopyType(pending.type);
                appendInst(
                    context, currentBlock, std::move(bindingInst));
                if (pending.type.isOwned() && !pending.type.isView()) {
                    appendInst(
                        context, currentBlock,
                        MirDropFlagInst{pending.name, pending.bindingKey, true});
                }
            }
            for (size_t i = 0; i < currentColumns.size(); ++i) {
                const PickPattern* pattern = first.patterns[i];
                const PickColumn& column = currentColumns[i];
                if (pattern && pattern->kind == PickPatternKind::Binding) {
                    if (branch.tag == "_" && first.patterns.size() == 1 &&
                        pattern == branch.pattern.get()) {
                        // Rewritten binding branch: the inserted `val`
                        // in the body defines the name.
                        continue;
                    }
                    MirBindingInst bindingInst{
                        false, pattern->name, column.type.describeQualified(),
                        column.type.name == "Unit"
                            ? MirValue{"unit", "Unit", true}
                            : column.value,
                        pattern->backendBindingKey,
                        mirPlaceKind(&column.type)};
                    bindingInst.plainCopyOut =
                        context.sema.isPlainCopyType(column.type);
                    appendInst(
                        context, currentBlock, std::move(bindingInst));
                    if (column.type.isOwned() && !column.type.isView()) {
                        appendInst(
                            context, currentBlock,
                            MirDropFlagInst{
                                pattern->name, pattern->backendBindingKey, true});
                    }
                } else if (column.ownedByPattern) {
                    // Disposal of a column the pick consumed: for
                    // the scrutinee column this is the exactly-once
                    // drop on the path that extracted no payload.
                    appendDropForValue(
                        context, currentBlock, column.value.text, column.type,
                        column.value.bindingKey, false, true);
                }
            }
            const std::string leafLabel = context.blockName("pick_branch");
            appendInst(context, currentBlock, MirGotoInst{leafLabel});
            return lowerLeaf(branch.body.get(), leafLabel);
        }

        const PickColumn column = currentColumns[splitColumn];
        const PickPattern* splitPattern = first.patterns[splitColumn];

        if (splitPattern->kind == PickPatternKind::Tuple) {
            std::vector<PickColumn> nextColumns;
            std::vector<PickColumn> fieldColumns;
            const bool columnBorrowed = column.borrowed || column.type.isView();
            for (size_t i = 0; i < column.type.params.size(); ++i) {
                const ResolvedType& fieldType = column.type.params[i];
                const ResolvedType bindingType = columnBorrowed
                    ? sema.borrowedPickBindingType(fieldType)
                    : fieldType;
                const std::string fieldName = context.tempName();
                appendInst(
                    context, currentBlock,
                    MirFieldInst{
                        fieldName, column.value, std::to_string(i),
                        bindingType.describeQualified()});
                MirValue fieldValue{
                    fieldName, bindingType.describeQualified(), false};
                fieldValue.placeKind = mirPlaceKind(&bindingType);
                fieldColumns.push_back(PickColumn{
                    fieldValue, bindingType, !columnBorrowed,
                    columnBorrowed &&
                        (bindingType.isView() ||
                         typeCarriesBorrow(bindingType))});
            }
            for (size_t i = 0; i < currentColumns.size(); ++i) {
                if (i == splitColumn) {
                    nextColumns.insert(nextColumns.end(), fieldColumns.begin(), fieldColumns.end());
                } else {
                    nextColumns.push_back(currentColumns[i]);
                }
            }
            std::vector<PickRow> nextRows;
            for (auto& row : currentRows) {
                const PickPattern* pattern = row.patterns[splitColumn];
                PickRow next;
                next.branchIndex = row.branchIndex;
                next.pending = row.pending;
                if (pattern && pattern->kind == PickPatternKind::Binding) {
                    next.pending.push_back(PendingBinding{
                        pattern->name, column.type, column.value, pattern->backendBindingKey});
                }
                for (size_t i = 0; i < row.patterns.size(); ++i) {
                    if (i == splitColumn) {
                        if (pattern && pattern->kind == PickPatternKind::Tuple) {
                            for (const auto& element : pattern->elements) {
                                next.patterns.push_back(element.get());
                            }
                            while (next.patterns.size() <
                                   i + column.type.params.size()) {
                                next.patterns.push_back(nullptr);
                            }
                        } else {
                            next.patterns.insert(
                                next.patterns.end(), column.type.params.size(), nullptr);
                        }
                    } else {
                        next.patterns.push_back(row.patterns[i]);
                    }
                }
                nextRows.push_back(std::move(next));
            }
            return compile(std::move(nextRows), std::move(nextColumns), currentBlock);
        }

        // Variant split: one flat switch over this column.
        const ChoiceInfo* choiceInfo = sema.lookupChoiceForType(column.type);
        std::vector<std::string> presentTags;
        bool hasWildcardRow = false;
        for (const auto& row : currentRows) {
            const PickPattern* pattern = row.patterns[splitColumn];
            if (isWildcardLike(pattern)) {
                hasWildcardRow = true;
            } else if (pattern->kind == PickPatternKind::Variant &&
                       std::find(presentTags.begin(), presentTags.end(), pattern->name) ==
                           presentTags.end()) {
                presentTags.push_back(pattern->name);
            }
        }

        struct CasePlan {
            std::string tag;
            std::vector<ResolvedType> payloadTypes;
            std::vector<ResolvedType> bindingTypes;
            std::vector<bool> bindingBorrowed;
            std::vector<std::string> payloadTemps;
            std::string label;
        };
        const bool columnBorrowed = column.borrowed || column.type.isView();
        std::vector<CasePlan> plans;
        std::vector<MirPickCase> cases;
        for (const auto& tag : presentTags) {
            CasePlan plan;
            plan.tag = tag;
            plan.label = context.blockName("pick_" + tag);
            if (choiceInfo) {
                const auto variantIt = choiceInfo->variants.find(tag);
                if (variantIt != choiceInfo->variants.end()) {
                    const auto choiceBindings =
                        buildTypeBindings(choiceInfo->typeParams, column.type.params);
                    for (const auto& payloadType : variantIt->second.payloadTypes) {
                        const ResolvedType substituted =
                            substituteType(payloadType, choiceBindings);
                        plan.payloadTypes.push_back(substituted);
                        plan.bindingTypes.push_back(columnBorrowed
                            ? sema.borrowedPickBindingType(substituted)
                            : substituted);
                        plan.bindingBorrowed.push_back(
                            columnBorrowed &&
                            sema.pickTypeContainsOwned(substituted));
                        plan.payloadTemps.push_back(context.tempName());
                    }
                }
            }
            MirPickCase pickCase{plan.tag, plan.payloadTemps, plan.label, {}};
            for (const ResolvedType& bindingType : plan.bindingTypes) {
                pickCase.bindingPlaceKinds.push_back(
                    mirPlaceKind(&bindingType));
            }
            pickCase.bindingBorrowed = plan.bindingBorrowed;
            pickCase.consumesScrutinee = std::any_of(
                plan.payloadTypes.begin(), plan.payloadTypes.end(),
                [&](const ResolvedType& payload) {
                    return sema.pickTypeContainsOwned(payload);
                });
            cases.push_back(std::move(pickCase));
            plans.push_back(std::move(plan));
        }
        // The wildcard case consumes the column only when a
        // variant no named row covers carries owned storage;
        // left with payload-less/plain variants it moves
        // nothing, exactly like spelling them by name, so
        // the holder stays readable after a write-back in
        // every consuming branch.
        bool wildcardConsumes = true;
        if (choiceInfo) {
            const auto choiceBindings = buildTypeBindings(
                choiceInfo->typeParams, column.type.params);
            wildcardConsumes = false;
            for (const auto& [name, variant] : choiceInfo->variants) {
                if (std::find(presentTags.begin(), presentTags.end(),
                              name) != presentTags.end()) {
                    continue;
                }
                for (const ResolvedType& payload :
                     variant.payloadTypes) {
                    if (sema.pickTypeContainsOwned(substituteType(
                            payload, choiceBindings))) {
                        wildcardConsumes = true;
                    }
                }
            }
        }
        std::string wildcardLabel;
        if (hasWildcardRow) {
            wildcardLabel = context.blockName("pick_wildcard");
            MirPickCase wildcardCase{"_", {}, wildcardLabel, {}};
            wildcardCase.consumesScrutinee = wildcardConsumes;
            cases.push_back(std::move(wildcardCase));
        }
        MirPickInst split{column.value, cases};
        split.consumesScrutinee = column.ownedByPattern &&
            !columnBorrowed &&
            sema.lookupChoiceForType(column.type) != nullptr &&
            pickTypeContainsOwned(sema, column.type);
        appendInst(context, currentBlock, std::move(split));

        bool anyContinues = false;
        const auto compileCase = [&](const CasePlan* plan, const std::string& label) {
            std::vector<PickColumn> nextColumns;
            for (size_t i = 0; i < currentColumns.size(); ++i) {
                if (i == splitColumn) {
                    if (plan) {
                        for (size_t p = 0; p < plan->payloadTypes.size(); ++p) {
                            MirValue payloadValue{
                                plan->payloadTemps[p],
                                plan->bindingTypes[p].describeQualified(),
                                false};
                            payloadValue.placeKind =
                                mirPlaceKind(&plan->bindingTypes[p]);
                            nextColumns.push_back(PickColumn{
                                payloadValue, plan->bindingTypes[p],
                                !columnBorrowed,
                                columnBorrowed &&
                                    (plan->bindingTypes[p].isView() ||
                                     typeCarriesBorrow(
                                         plan->bindingTypes[p]))});
                        }
                    }
                } else {
                    nextColumns.push_back(currentColumns[i]);
                }
            }
            std::vector<PickRow> nextRows;
            for (const auto& row : currentRows) {
                const PickPattern* pattern = row.patterns[splitColumn];
                const bool wildcardRow = isWildcardLike(pattern);
                if (plan && !wildcardRow &&
                    !(pattern->kind == PickPatternKind::Variant && pattern->name == plan->tag)) {
                    continue;
                }
                if (!plan && !wildcardRow) {
                    continue;
                }
                PickRow next;
                next.branchIndex = row.branchIndex;
                next.pending = row.pending;
                if (wildcardRow && pattern && pattern->kind == PickPatternKind::Binding) {
                    next.pending.push_back(PendingBinding{
                        pattern->name, column.type, column.value, pattern->backendBindingKey});
                }
                for (size_t i = 0; i < row.patterns.size(); ++i) {
                    if (i == splitColumn) {
                        if (plan) {
                            if (wildcardRow) {
                                next.patterns.insert(
                                    next.patterns.end(), plan->payloadTypes.size(), nullptr);
                            } else {
                                for (const auto& element : pattern->elements) {
                                    next.patterns.push_back(element.get());
                                }
                                while (next.patterns.size() <
                                       i + plan->payloadTypes.size()) {
                                    next.patterns.push_back(nullptr);
                                }
                            }
                        }
                        // Wildcard case: the column is consumed; a
                        // binding row recorded it as pending, a plain
                        // wildcard drops it below.
                    } else {
                        next.patterns.push_back(row.patterns[i]);
                    }
                }
                nextRows.push_back(std::move(next));
            }
            const size_t caseBlock = context.addBlock(label);
            if (!plan && column.ownedByPattern) {
                // Wildcard rows discard this column value. Binding rows
                // recorded it as pending and move it at the leaf, so
                // only drop when no row binds it: rows are tried in
                // order and the first wildcard row is the one that
                // can match here only if earlier rows do not, which
                // the decision tree structure guarantees per path.
                const bool anyBindingRow = std::any_of(
                    currentRows.begin(), currentRows.end(), [&](const PickRow& row) {
                        const PickPattern* pattern = row.patterns[splitColumn];
                        return pattern && pattern->kind == PickPatternKind::Binding;
                    });
                if (!anyBindingRow && wildcardConsumes) {
                    appendDropForValue(
                        context, caseBlock, column.value.text, column.type,
                        column.value.bindingKey, false, true);
                }
            }
            anyContinues = compile(std::move(nextRows), std::move(nextColumns), caseBlock) ||
                anyContinues;
        };
        for (const auto& plan : plans) {
            compileCase(&plan, plan.label);
        }
        if (hasWildcardRow) {
            compileCase(nullptr, wildcardLabel);
        }
        return anyContinues;
    };

    return compile(rows, columns, blockIndex);
}

void appendDropInsts(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::vector<DropAction>* drops) {
    if (!drops) {
        return;
    }
    for (const auto& drop : *drops) {
        appendDropForValue(
            context, blockIndex, drop.name, drop.type, drop.bindingKey, drop.conditional);
    }
}

} // namespace mir_detail

} // namespace claw::frontend
