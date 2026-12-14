#include "ir/oir/oir_internal.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace claw::frontend {

using namespace oir_detail;

namespace oir_detail {

std::string quoted(const std::string& text) {
    return '"' + text + '"';
}

std::string binaryOpName(const std::string& op) {
    if (op == "+") return "add";
    if (op == "-") return "sub";
    if (op == "*") return "mul";
    if (op == "/") return "div";
    if (op == "%") return "rem";
    if (op == "==") return "eq";
    if (op == "!=") return "neq";
    if (op == "<") return "lt";
    if (op == "<=") return "lte";
    if (op == ">") return "gt";
    if (op == ">=") return "gte";
    if (op == "..") return "range_exclusive";
    if (op == "..=") return "range_inclusive";
    if (op == "in") return "in";
    return "op";
}

std::vector<OirRealm> canonicalizeRealmOrder(std::vector<OirRealm> realms, std::string_view entryRealm) {
    std::stable_sort(realms.begin(), realms.end(), [&](const OirRealm& left, const OirRealm& right) {
        const bool leftIsEntry = left.name == entryRealm;
        const bool rightIsEntry = right.name == entryRealm;
        if (leftIsEntry != rightIsEntry) {
            return leftIsEntry;
        }
        return left.name < right.name;
    });
    return realms;
}

std::string exprType(const SemanticAnalyzer& sema, const Expr* expr) {
    const auto* type = sema.lookupExprType(expr);
    return type ? type->describe() : std::string("<unknown>");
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

std::string calleeText(const Expr* expr) {
    if (!expr) {
        return "<callee>";
    }
    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        return ident->name;
    }
    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return calleeText(member->object.get()) + "." + member->member;
    }
    return "<callee>";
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

std::optional<OirExternalCallInfo> externalCallInfo(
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
            return OirExternalCallInfo{
                info.dependencyRoot,
                info.abi.empty() ? std::string("claw") : info.abi,
                info.linkageName.empty() ? tailSegment(callee) : info.linkageName,
                info.rawOnly,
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
    return OirExternalCallInfo{dependencyRoot, "opaque", linkageName, true, true};
}

std::optional<std::string> builtinCallTag(const SemanticAnalyzer& sema, const CallExpr* call) {
    if (!call) {
        return std::nullopt;
    }

    if (const auto methodSignature = sema.lookupMethodSignature(call->callee.get());
        methodSignature.has_value() && methodSignature->isBuiltin) {
        return methodSignature->receiverType.name + "." + methodSignature->name;
    }

    auto* member = dynamic_cast<const MemberExpr*>(call->callee.get());
    if (!member) {
        return std::nullopt;
    }

    auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get());
    if (!objectIdent) {
        return std::nullopt;
    }

    if (objectIdent->name == "Anchor" && member->member == "new") {
        return std::string("Anchor.new");
    }

    if (objectIdent->name == "Arena" && member->member == "new") {
        return std::string("Arena.new");
    }

    if (objectIdent->name == "String" && member->member == "from") {
        return std::string("String.from");
    }

    return std::nullopt;
}

SymbolLinkInfo localLinkInfo(std::string_view realmName, std::string_view name, bool isShared) {
    SymbolLinkInfo info;
    info.symbol = std::string(realmName.empty() ? std::string_view("<unknown>") : realmName) + "::" + std::string(name);
    info.abi = "claw";
    info.linkage = isShared ? LinkageKind::Shared : LinkageKind::Internal;
    info.ffiStable = false;
    return info;
}

void appendInst(FunctionLoweringContext& context, size_t blockIndex, OirInst inst) {
    context.function.blocks[blockIndex].insts.push_back(std::move(inst));
}

bool hasOwnedTupleField(const ResolvedType& type) {
    if (type.name == "Tuple") {
        return std::any_of(type.params.begin(), type.params.end(), hasOwnedTupleField);
    }
    return type.isOwned();
}

bool hasBorrowedStorage(const ResolvedType& type) {
    if (type.isView() || !type.scopeName.empty() || !type.viewScope.empty() || type.name == "Span") {
        return true;
    }
    return std::any_of(type.params.begin(), type.params.end(), hasBorrowedStorage);
}

void appendUniqueTemporaryDrop(std::vector<OirTemporaryDrop>& drops, const OirTemporaryDrop& drop) {
    if (drop.name.empty()) {
        return;
    }
    const auto duplicate = std::find_if(drops.begin(), drops.end(), [&](const OirTemporaryDrop& candidate) {
        return candidate.name == drop.name && candidate.type == drop.type && candidate.bindingKey == drop.bindingKey;
    });
    if (duplicate == drops.end()) {
        drops.push_back(drop);
    }
}

void appendUniqueTemporaryDrop(std::vector<OirTemporaryDrop>& drops, const OirValue& value) {
    appendUniqueTemporaryDrop(drops, OirTemporaryDrop{value.text, value.type, value.bindingKey});
}

void appendTemporaryDrops(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::vector<OirTemporaryDrop>& drops) {
    for (auto it = drops.rbegin(); it != drops.rend(); ++it) {
        appendInst(context, blockIndex, OirDropInst{it->name, it->type, it->bindingKey});
    }
}

bool methodReturnsBorrowFromReceiver(const MethodSignature& method) {
    return method.viewReturnFromReceiver ||
        (method.function.viewReturnSourceParam.has_value() &&
         *method.function.viewReturnSourceParam == std::numeric_limits<size_t>::max()) ||
        (method.function.scopeReturnSourceParam.has_value() &&
         *method.function.scopeReturnSourceParam == std::numeric_limits<size_t>::max());
}

bool callReturnsBorrowFromArgument(
    const FunctionSignature* signature,
    const MethodSignature* method,
    size_t argumentIndex) {
    return (signature &&
            ((signature->viewReturnSourceParam.has_value() && *signature->viewReturnSourceParam == argumentIndex) ||
             (signature->scopeReturnSourceParam.has_value() && *signature->scopeReturnSourceParam == argumentIndex))) ||
        (method && method->viewReturnSourceArg.has_value() && *method->viewReturnSourceArg == argumentIndex);
}

void appendDropForValue(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::string& name,
    const ResolvedType& type,
    const std::string& bindingKey) {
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
                OirFieldInst{
                    fieldName,
                    OirValue{name, type.describe(), false, false, bindingKey},
                    std::to_string(i),
                    fieldType.describe()});
            appendDropForValue(context, blockIndex, fieldName, fieldType);
        }
        return;
    }
    if (type.isOwned()) {
        appendInst(context, blockIndex, OirDropInst{name, type.describe(), bindingKey});
    }
}

void lowerTuplePickPattern(
    const PickPattern* pattern,
    const OirValue& tupleValue,
    const ResolvedType& tupleType,
    FunctionLoweringContext& context,
    size_t blockIndex) {
    if (!pattern || pattern->kind != PickPatternKind::Tuple || tupleType.name != "Tuple") {
        return;
    }

    for (size_t i = 0; i < pattern->elements.size() && i < tupleType.params.size(); ++i) {
        const PickPattern* element = pattern->elements[i].get();
        const ResolvedType& fieldType = tupleType.params[i];
        const std::string type = fieldType.describe();
        if (!element || element->kind == PickPatternKind::Wildcard) {
            continue;
        }

        if (element->kind == PickPatternKind::Tuple) {
            const std::string fieldValueName = context.tempName();
            appendInst(
                context,
                blockIndex,
                OirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
            lowerTuplePickPattern(
                element,
                OirValue{fieldValueName, type, false},
                fieldType,
                context,
                blockIndex);
            continue;
        }

        if (fieldType.name == "Unit") {
            appendInst(
                context,
                blockIndex,
                OirBindingInst{
                    false,
                    element->name,
                    type,
                    OirValue{"unit", "Unit", true},
                    element->backendBindingKey});
            continue;
        }

        const std::string fieldValueName = context.tempName();
        appendInst(
            context,
            blockIndex,
            OirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
        appendInst(
                context,
                blockIndex,
                OirBindingInst{
                    false,
                    element->name,
                    type,
                    OirValue{fieldValueName, type, false},
                    element->backendBindingKey});
    }
}

void lowerTupleBindingPattern(
    const PickPattern* pattern,
    const OirValue& tupleValue,
    const ResolvedType& tupleType,
    FunctionLoweringContext& context,
    size_t blockIndex) {
    if (!pattern || pattern->kind != PickPatternKind::Tuple || tupleType.name != "Tuple") {
        return;
    }

    for (size_t i = 0; i < pattern->elements.size() && i < tupleType.params.size(); ++i) {
        const PickPattern* element = pattern->elements[i].get();
        const ResolvedType& fieldType = tupleType.params[i];
        const std::string type = fieldType.describe();
        if (!element) {
            continue;
        }

        if (element->kind == PickPatternKind::Wildcard) {
            if (hasOwnedTupleField(fieldType)) {
                const std::string fieldValueName = context.tempName();
                appendInst(
                    context,
                    blockIndex,
                    OirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
                appendDropForValue(context, blockIndex, fieldValueName, fieldType);
            }
            continue;
        }

        if (element->kind == PickPatternKind::Tuple) {
            const std::string fieldValueName = context.tempName();
            appendInst(
                context,
                blockIndex,
                OirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
            lowerTupleBindingPattern(
                element,
                OirValue{fieldValueName, type, false},
                fieldType,
                context,
                blockIndex);
            continue;
        }

        if (fieldType.name == "Unit") {
            appendInst(
                context,
                blockIndex,
                OirBindingInst{
                    false,
                    element->name,
                    type,
                    OirValue{"unit", "Unit", true},
                    element->backendBindingKey});
            continue;
        }

        const std::string fieldValueName = context.tempName();
        appendInst(
            context,
            blockIndex,
            OirFieldInst{fieldValueName, tupleValue, std::to_string(i), type});
        appendInst(
            context,
            blockIndex,
            OirBindingInst{
                false,
                element->name,
                type,
                OirValue{fieldValueName, type, false},
                element->backendBindingKey});
    }
}

void appendDropInsts(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::vector<DropAction>* drops) {
    if (!drops) {
        return;
    }
    for (const auto& drop : *drops) {
        appendDropForValue(context, blockIndex, drop.name, drop.type, drop.bindingKey);
    }
}

} // namespace oir_detail

} // namespace claw::frontend
