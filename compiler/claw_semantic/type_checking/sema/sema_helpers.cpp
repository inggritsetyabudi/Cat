#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <charconv>
#include <cstddef>

namespace claw::frontend {

using namespace sema_detail;

namespace sema_detail {

ResolvedType makePlainType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Plain;
    return type;
}

ResolvedType makeOwnedType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Owned;
    return type;
}

ResolvedType makeStrViewType() {
    ResolvedType type;
    type.name = "Str";
    type.viewKind = "ref";
    type.category = TypeCategory::View;
    return type;
}

bool isInt32RangeType(const ResolvedType& type) {
    return type.name == "Range" && type.isPlain() && type.params.size() == 1 &&
        type.params.front().name == "Int32" && type.params.front().isPlain() &&
        type.params.front().params.empty();
}
bool isSupportedFixedArrayType(const ResolvedType& type) {
    // Array[T, N] with unrestricted T (PRD section 22 point 5):
    // plain for plain elements, owned when elements drop.
    return type.name == "Array" &&
        (type.isPlain() || type.isOwned() || type.isView()) &&
        type.params.size() == 2 && type.params[1].isPlain();
}
// Borrow-carrier Maybe: Maybe[Str] (range view) and
// Maybe[Span[T]] (try_span, PRD section 22 point 4). The borrow
// lives in the Some payload, so provenance, escape and must-use
// handling treat the whole Maybe as a borrow carrier. (The name
// predates try_span; it covers both payloads.)
bool isBorrowedStrMaybeType(const ResolvedType& type) {
    if (type.name != "Maybe" || type.params.size() != 1) {
        return false;
    }
    const ResolvedType& payload = type.params.front();
    if (payload.name == "Str") {
        return payload.isView() && payload.viewKind == "ref" &&
            payload.params.empty();
    }
    return payload.name == "Span" && payload.params.size() == 1 &&
        payload.viewKind.empty();
}

bool isBorrowedSpanMaybeType(const ResolvedType& type) {
    // try_span result: the Span borrow lives in the Some payload,
    // so the whole Maybe is a borrow carrier like Maybe[ref Str];
    // the owner must not resize while it is live.
    return type.name == "Maybe" && type.params.size() == 1 &&
        type.params.front().name == "Span" && !type.params.front().isView() &&
        type.params.front().params.size() == 1;
}

bool isBorrowedArenaResultType(const ResolvedType& type) {
    // try_get / try_get_mut result: the borrow lives in the Ok
    // payload, so provenance and must-use handling treat the whole
    // Result as a borrow carrier, like Maybe[Str].
    return type.name == "Result" && type.params.size() == 2 &&
        type.params.front().isView() && type.params.front().viewScope.empty() &&
        type.params[1].name == "ArenaError" && type.params[1].params.empty() &&
        type.params[1].viewKind.empty();
}

bool hasBorrowedStorageType(const ResolvedType& type) {
    if (type.isView() || !type.scopeName.empty() || !type.viewScope.empty() || type.name == "Span") {
        return true;
    }
    return std::any_of(type.params.begin(), type.params.end(), hasBorrowedStorageType);
}

std::string stringOwnershipHint(const ResolvedType& expected, const ResolvedType& actual) {
    const std::string expectedName = canonicalTypeName(expected.name);
    const std::string actualName = canonicalTypeName(actual.name);
    if (expectedName == "String" && actualName == "Str") {
        return ". Hint: use `String.from(str)` when an owned copy is required.";
    }
    if (expectedName == "Str" && actualName == "String") {
        return ". Hint: call `value.as_str()` for a borrowed view and keep the owner in scope for the whole use.";
    }
    return {};
}

void inheritMaybeStrViewScope(ResolvedType& maybeType, const ResolvedType& sourceType) {
    if (isBorrowedStrMaybeType(maybeType) &&
        maybeType.params.front().name == "Str" &&
        maybeType.params.front().viewScope.empty()) {
        maybeType.params.front().viewScope = sourceType.viewScope;
    }
}

bool isPlainTupleDestructuringField(const ResolvedType& type) {
    if (type.name == "Id" && type.isPlain() && type.params.size() == 1 &&
        type.viewKind.empty() && type.scopeName.empty() && type.viewScope.empty()) {
        return true;
    }
    if (!type.isPlain() || type.isOwned() || type.isView() || type.name == "Span" || type.isUnknown() ||
        type.isOpaqueExternal() || type.isGeneric || !type.scopeName.empty() || !type.viewScope.empty()) {
        return false;
    }
    for (const auto& parameter : type.params) {
        if (!isPlainTupleDestructuringField(parameter)) {
            return false;
        }
    }
    return true;
}

bool isSupportedTupleDestructuringField(const ResolvedType& type) {
    if (isPlainTupleDestructuringField(type)) {
        return true;
    }
    if (type.isView() || type.isUnknown() || type.isOpaqueExternal() || type.isGeneric ||
        !type.scopeName.empty() || !type.viewScope.empty()) {
        return false;
    }
    if (type.name == "Tuple" && type.isOwned()) {
        return std::all_of(type.params.begin(), type.params.end(), isSupportedTupleDestructuringField);
    }
    if (type.name == "Anchor" && type.isOwned() && type.params.size() == 1) {
        return isPlainTupleDestructuringField(type.params.front());
    }
    return false;
}

bool hasNestedTuplePattern(const PickPattern* pattern) {
    if (!pattern || pattern->kind != PickPatternKind::Tuple) {
        return false;
    }
    return std::any_of(pattern->elements.begin(), pattern->elements.end(), [](const auto& element) {
        return element && (element->kind == PickPatternKind::Tuple || hasNestedTuplePattern(element.get()));
    });
}

bool containsOwnedTupleValue(const ResolvedType& type) {
    if (type.name == "Tuple" && type.isOwned()) {
        return true;
    }
    return std::any_of(type.params.begin(), type.params.end(), containsOwnedTupleValue);
}

std::optional<size_t> parseTupleProjectionIndex(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    size_t index = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), index);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return index;
}

bool startsWithUppercase(const std::string& name) {
    return !name.empty() && std::isupper(static_cast<unsigned char>(name.front())) != 0;
}

bool startsWithLowercase(const std::string& name) {
    return !name.empty() && std::islower(static_cast<unsigned char>(name.front())) != 0;
}

bool isRawAddressTypeName(const std::string& name) {
    return name == "Addr" || name == "RawPtr" || name == "RawMut";
}

bool isRuntimePrintableType(const ResolvedType& type) {
    if (type.isUnknown() || type.name == "Never") {
        return true;
    }
    // Runtime dispatch uses the underlying value type, including for borrowed
    // arguments. Match llvmType's literal and view-prefix normalization rather
    // than rejecting a supported scalar/string merely because it is borrowed.
    if (type.name == "Str" || type.name == "String") {
        return type.params.empty();
    }
    // Span/Vec/Map/Set/Queue are aggregates, not text: printing one
    // would dump raw element bytes on the legacy buffer path and be
    // rejected by the direct admission, so reject it here instead.
    if (type.name == "CStr" || type.name == "OwnedCStr" ||
        type.name == "Addr" || type.name == "RawPtr" || type.name == "RawMut" ||
        type.name == "Fn" || type.name == "Anchor") {
        return true;
    }
    if (!type.params.empty()) {
        return false;
    }
    return type.name == "IntLiteral" || type.name == "FloatLiteral" ||
        type.name == "Bool" || type.name == "Char" ||
        type.name == "Int8" || type.name == "UInt8" ||
        type.name == "Int16" || type.name == "UInt16" ||
        type.name == "Int32" || type.name == "UInt32" ||
        type.name == "Int64" || type.name == "UInt64" ||
        type.name == "Int128" || type.name == "UInt128" ||
        type.name == "USize" || type.name == "Float32" || type.name == "Float64";
}

std::string describeCalleeExpr(const Expr* expr) {
    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        return ident->name;
    }

    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return describeCalleeExpr(member->object.get()) + "." + member->member;
    }

    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // `make().f`, not `<callee>.f`: the receiver form is the
        // useful part of the diagnostic.
        return describeCalleeExpr(call->callee.get()) + "()";
    }

    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return describeCalleeExpr(index->object.get()) + "[...]";
    }

    return "<callee>";
}

bool arenaStaticCall(
    const Expr* callee,
    std::string& headName,
    std::string& memberName,
    const Expr*& payloadExpr) {
    const auto* member = dynamic_cast<const MemberExpr*>(callee);
    if (!member) {
        return false;
    }
    memberName = member->member;
    payloadExpr = nullptr;
    const auto arenaHeadName = [](const std::string& name) {
        const std::string canonical = canonicalTypeName(name);
        return canonical == "Arena" || canonical == "Pool" ||
                       canonical == "Id"
                   ? canonical
                   : std::string{};
    };
    if (const auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
        headName = arenaHeadName(objectIdent->name);
        return !headName.empty();
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(member->object.get())) {
        const auto* headIdent = dynamic_cast<const IdentExpr*>(index->object.get());
        if (!headIdent) {
            return false;
        }
        headName = arenaHeadName(headIdent->name);
        if (headName.empty()) {
            return false;
        }
        payloadExpr = index->index.get();
        return true;
    }
    return false;
}

bool isArenaNewCall(const Expr* callee) {
    std::string headName;
    std::string memberName;
    const Expr* payloadExpr = nullptr;
    return arenaStaticCall(callee, headName, memberName, payloadExpr) &&
        (headName == "Arena" || headName == "Pool") && memberName == "new";
}

std::unique_ptr<TypeNode> decodeTypeExpr(const Expr* expr) {
    if (!expr) {
        return nullptr;
    }
    if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        auto type = std::make_unique<TypeNode>();
        type->span = ident->span;
        type->name = ident->name;
        return type;
    }
    if (const auto* literal = dynamic_cast<const IntExpr*>(expr)) {
        auto type = std::make_unique<TypeNode>();
        type->span = literal->span;
        type->name = literal->value;
        type->isIntegerConst = true;
        type->integerConstValue = literal->value;
        return type;
    }
    if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        auto type = std::make_unique<TypeNode>();
        type->span = tuple->span;
        type->name = "Tuple";
        type->isTuple = true;
        for (const auto& element : tuple->elements) {
            auto param = decodeTypeExpr(element.get());
            if (!param) {
                return nullptr;
            }
            type->params.push_back(std::move(param));
        }
        return type;
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        const auto* headIdent = dynamic_cast<const IdentExpr*>(index->object.get());
        if (!headIdent) {
            return nullptr;
        }
        auto type = std::make_unique<TypeNode>();
        type->span = index->span;
        type->name = headIdent->name;
        if (const auto* tuple = dynamic_cast<const TupleExpr*>(index->index.get())) {
            for (const auto& element : tuple->elements) {
                auto param = decodeTypeExpr(element.get());
                if (!param) {
                    return nullptr;
                }
                type->params.push_back(std::move(param));
            }
        } else {
            auto param = decodeTypeExpr(index->index.get());
            if (!param) {
                return nullptr;
            }
            type->params.push_back(std::move(param));
        }
        return type;
    }
    if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        auto type = decodeTypeExpr(borrow->target.get());
        if (!type) {
            return nullptr;
        }
        type->viewKind = borrow->isMutable ? "ref mut" : "ref";
        type->viewScope = borrow->scopeName;
        return type;
    }
    if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // `fn(A, B) -> R` encoded by the parser (see
        // encodeTypeAsExpr): parameters first, return type last.
        const auto* marker = dynamic_cast<const IdentExpr*>(call->callee.get());
        if (!marker || marker->name != "__fn_type_args" ||
            call->args.empty()) {
            return nullptr;
        }
        auto type = std::make_unique<TypeNode>();
        type->span = call->span;
        type->name = "Fn";
        type->isFnType = true;
        for (std::size_t i = 0; i + 1 < call->args.size(); ++i) {
            auto param = decodeTypeExpr(call->args[i].get());
            if (!param) {
                return nullptr;
            }
            type->params.push_back(std::move(param));
        }
        type->fnReturnType = decodeTypeExpr(call->args.back().get());
        if (!type->fnReturnType) {
            return nullptr;
        }
        return type;
    }
    return nullptr;
}

IdentExpr* builtinHeadIdent(Expr* callee) {
    auto* member = dynamic_cast<MemberExpr*>(callee);
    if (!member) {
        return nullptr;
    }
    if (auto* objectIdent = dynamic_cast<IdentExpr*>(member->object.get())) {
        return objectIdent;
    }
    if (auto* index = dynamic_cast<IndexExpr*>(member->object.get())) {
        return dynamic_cast<IdentExpr*>(index->object.get());
    }
    return nullptr;
}

bool isAnchorStaticConstructorCall(const Expr* callee) {
    const auto* member = dynamic_cast<const MemberExpr*>(callee);
    if (!member) {
        return false;
    }
    const auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get());
    return objectIdent && canonicalTypeName(objectIdent->name) == "Anchor" &&
           member->member == "new";
}

bool isStringFromCall(const Expr* callee) {
    const auto* member = dynamic_cast<const MemberExpr*>(callee);
    if (!member) {
        return false;
    }
    const auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get());
    return objectIdent && canonicalTypeName(objectIdent->name) == "String" &&
           member->member == "from";
}

bool isCharFromCall(const Expr* callee) {
    const auto* member = dynamic_cast<const MemberExpr*>(callee);
    if (!member) {
        return false;
    }
    const auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get());
    return objectIdent && canonicalTypeName(objectIdent->name) == "Char" &&
           member->member == "from";
}

bool isStaticStringLiteral(const Expr* expr) {
    return dynamic_cast<const StringExpr*>(expr) != nullptr;
}

bool isOwnedTemporaryExpression(const SemanticAnalyzer& sema, const Expr* expr) {
    const auto* type = sema.lookupExprType(expr);
    return type && type->isOwned() &&
        !sema.isPlaceExpression(expr) && !isStaticStringLiteral(expr);
}

bool projectsFromOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr) {
    const Expr* owner = nullptr;
    if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        owner = member->object.get();
    } else if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        owner = index->object.get();
    }

    if (!owner || sema.isPlaceExpression(owner) || isStaticStringLiteral(owner)) {
        return false;
    }
    const auto* ownerType = sema.lookupExprType(owner);
    return ownerType && ownerType->isOwned();
}

bool callsBorrowingMethodOnOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr) {
    const auto* call = dynamic_cast<const CallExpr*>(expr);
    const auto* member = call ? dynamic_cast<const MemberExpr*>(call->callee.get()) : nullptr;
    if (!member) {
        return false;
    }

    const auto method = sema.lookupMethodSignature(call->callee.get());
    const Expr* receiver = member->object.get();
    if (!method || !method->receiverType.isView()) {
        return false;
    }
    const bool returnsBorrowFromReceiver = method->viewReturnFromReceiver ||
        (method->function.viewReturnSourceParam.has_value() && *method->function.viewReturnSourceParam == SIZE_MAX) ||
        (method->function.scopeReturnSourceParam.has_value() && *method->function.scopeReturnSourceParam == SIZE_MAX);
    return returnsBorrowFromReceiver && isOwnedTemporaryExpression(sema, receiver);
}

bool callReturnsBorrowFromOwnedTemporaryArgument(
    const SemanticAnalyzer& sema,
    const CallExpr* call,
    const FunctionSignature* signature,
    const MethodSignature* method) {
    if (!call) {
        return false;
    }

    for (size_t i = 0; i < call->args.size(); ++i) {
        if (!isOwnedTemporaryExpression(sema, call->args[i].get())) {
            continue;
        }
        const bool signatureReturnsBorrowFromArg = signature &&
            ((signature->viewReturnSourceParam.has_value() && *signature->viewReturnSourceParam == i) ||
             (signature->scopeReturnSourceParam.has_value() && *signature->scopeReturnSourceParam == i));
        const bool methodReturnsBorrowFromArg = method &&
            method->viewReturnSourceArg.has_value() && *method->viewReturnSourceArg == i;
        if (signatureReturnsBorrowFromArg || methodReturnsBorrowFromArg) {
            return true;
        }
    }
    return false;
}

bool expressionReturnsBorrowFromOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr);

bool blockTailReturnsBorrowFromOwnedTemporary(const SemanticAnalyzer& sema, const BlockStmt* block) {
    if (!block || block->statements.empty()) {
        return false;
    }
    const auto* tail = dynamic_cast<const ExprStmt*>(block->statements.back().get());
    return tail && expressionReturnsBorrowFromOwnedTemporary(sema, tail->expr.get());
}

bool expressionReturnsBorrowFromOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr) {
    if (!expr) {
        return false;
    }
    const ResolvedType* resultType = sema.lookupExprType(expr);
    if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
        const auto* member = dynamic_cast<const MemberExpr*>(call->callee.get());
        const auto method = member ? sema.lookupMethodSignature(call->callee.get()) : std::nullopt;
        const FunctionSignature* signature = method.has_value()
            ? &method->function
            : sema.lookupCallableSignature(call->callee.get());
        if (method.has_value() && member && resultType && hasBorrowedStorageType(*resultType) &&
            callsBorrowingMethodOnOwnedTemporary(sema, call)) {
            return true;
        }
        if (callReturnsBorrowFromOwnedTemporaryArgument(
                sema,
                call,
                signature,
                method.has_value() ? &*method : nullptr)) {
            return true;
        }
        if (!resultType || !hasBorrowedStorageType(*resultType)) {
            return false;
        }
        const bool returnsBorrowFromReceiver = method.has_value() &&
            (method->viewReturnFromReceiver ||
             (method->function.viewReturnSourceParam.has_value() &&
              *method->function.viewReturnSourceParam == SIZE_MAX) ||
             (method->function.scopeReturnSourceParam.has_value() &&
              *method->function.scopeReturnSourceParam == SIZE_MAX));
        if (returnsBorrowFromReceiver && member &&
            expressionReturnsBorrowFromOwnedTemporary(sema, member->object.get())) {
            return true;
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            const bool returnsBorrowFromArg =
                (signature &&
                 ((signature->viewReturnSourceParam.has_value() && *signature->viewReturnSourceParam == i) ||
                  (signature->scopeReturnSourceParam.has_value() && *signature->scopeReturnSourceParam == i))) ||
                (method.has_value() && method->viewReturnSourceArg.has_value() && *method->viewReturnSourceArg == i);
            if (returnsBorrowFromArg && expressionReturnsBorrowFromOwnedTemporary(sema, call->args[i].get())) {
                return true;
            }
        }
        return false;
    }
    if (!resultType || !hasBorrowedStorageType(*resultType)) {
        return false;
    }
    if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return expressionReturnsBorrowFromOwnedTemporary(sema, member->object.get());
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return expressionReturnsBorrowFromOwnedTemporary(sema, index->object.get());
    }
    if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return isOwnedTemporaryExpression(sema, borrow->target.get()) ||
            expressionReturnsBorrowFromOwnedTemporary(sema, borrow->target.get());
    }
    if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        return std::any_of(tuple->elements.begin(), tuple->elements.end(), [&](const auto& element) {
            return expressionReturnsBorrowFromOwnedTemporary(sema, element.get());
        });
    }
    if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        return std::any_of(array->elements.begin(), array->elements.end(), [&](const auto& element) {
            return expressionReturnsBorrowFromOwnedTemporary(sema, element.get());
        });
    }
    if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
        return std::any_of(shape->fields.begin(), shape->fields.end(), [&](const ShapeInitField& field) {
            return expressionReturnsBorrowFromOwnedTemporary(sema, field.value.get());
        });
    }
    return false;
}

bool containsAnchorPayload(const ResolvedType& type) {
    if (canonicalTypeName(type.name) == "Anchor") {
        return true;
    }
    return std::any_of(type.params.begin(), type.params.end(), containsAnchorPayload);
}

bool isAnchorPayloadTypeAllowed(const ResolvedType& type) {
    if (type.isUnknown() || type.isOpaqueExternal() || type.isView() ||
        !type.scopeName.empty() || !type.viewScope.empty()) {
        return false;
    }

    if (containsAnchorPayload(type)) {
        return false;
    }

    const std::string base = canonicalTypeName(type.name);
    if (base == "Span" || base == "CStr" || isRawAddressTypeName(base)) {
        return false;
    }
    return std::all_of(type.params.begin(), type.params.end(), isAnchorPayloadTypeAllowed);
}

std::string anchorPayloadTypeError(const ResolvedType& type) {
    if (containsAnchorPayload(type)) {
        return "Anchor.new(...) cannot store payload type `" + type.describe() +
            "` because it contains a nested Anchor; dropping the outer Anchor does not recursively destroy its payload. Recursive Anchor payload destruction is not supported.";
    }
    if (canonicalTypeName(type.name) == "Str") {
        return "Anchor.new(...) cannot store borrowed Str view `" + type.describe() +
            "`. Hint: create owned text with `String.from(view)` before anchoring it.";
    }
    return "Anchor.new(...) requires an owned payload with stable ownership. " +
        type.describe() + " cannot be anchored directly. Hint: pass an owned value; for text, use `String.from(view)`.";
}

ResolvedType makeOpaqueExternalCallType(const Expr* callee) {
    return makeOpaqueExternalType(describeCalleeExpr(callee));
}

std::string opaqueExternalValueUseMessage(const ResolvedType& type, const std::string& context) {
    const std::string subject = type.name.empty()
        ? std::string("Opaque external call result")
        : "Opaque external call result from '" + type.name + "'";
    return subject + " may only be used as a standalone statement, not in " + context + ".";
}

std::string opaqueExternalRawRequirementMessage(const Expr* callee) {
    return "Opaque external call '" + describeCalleeExpr(callee) +
        "' requires an explicit raw block or a shared typed import contract.";
}

std::string typedExternalRawRequirementMessage(const Expr* callee, bool fromForeignBlock) {
    if (fromForeignBlock) {
        return "Foreign call '" + describeCalleeExpr(callee) +
            "' may only be called inside a `raw { }` block, wrapped by a "
            "safe Cat function. Hint: move the call into `raw { ... }` "
            "inside a wrapper whose signature stays safe.";
    }
    return "External call '" + describeCalleeExpr(callee) +
        "' is declared raw-only and requires an explicit raw block.";
}

ResolvedType asViewType(const ResolvedType& base, const std::string& viewKind) {
    ResolvedType adapted = base;
    adapted.viewKind = viewKind;
    adapted.viewScope = base.viewScope;
    adapted.category = viewKind.empty() ? base.category : TypeCategory::View;
    return adapted;
}

} // namespace sema_detail

} // namespace claw::frontend
