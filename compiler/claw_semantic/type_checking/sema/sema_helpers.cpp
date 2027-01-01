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

bool isUSizeRangeType(const ResolvedType& type) {
    return type.name == "Range" && type.isPlain() && type.params.size() == 1 &&
        type.params.front().name == "USize" && type.params.front().isPlain() &&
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
    if (payload.isView() &&
        (payload.viewKind == "ref" || payload.viewKind == "ref mut")) {
        // Maybe[ref Str] (range view), Maybe[ref V]
        // (Map.get, 2026-12-24), and Maybe[ref mut V]
        // (Map.get_mut, 2026-12-26): the payload borrow is
        // rooted in the owner the Maybe came from, so the
        // carrier can be bound, picked, and returned from a
        // `ref mut` parameter exactly like its shared mirror,
        // with the exclusive borrow tracked on the owner.
        return payload.scopeName.empty() && payload.viewScope.empty();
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
    // Result as a borrow carrier, like Maybe[Str]. The as_c_str
    // result `Result[raw CStr, CStrError]` is the same carrier
    // shape: the Ok payload borrows the receiver text.
    return type.name == "Result" && type.params.size() == 2 &&
        type.params.front().isView() && type.params.front().viewScope.empty() &&
        ((type.params[1].name == "ArenaError" &&
          type.params[1].params.empty() &&
          type.params[1].viewKind.empty()) ||
         (type.params.front().name == "CStr" &&
          type.params.front().viewKind == "raw" &&
          type.params[1].name == "CStrError" &&
          type.params[1].params.empty() &&
          type.params[1].viewKind.empty()));
}

// A type that carries a confined raw borrow anywhere inside
// it: `raw CStr` (the as_c_str Ok payload or its Result
// carrier), `raw Bytes` or `raw MutBytes` (the as_bytes /
// as_mut_bytes values). Such a value exists only as a
// `foreign c` argument inside `raw { }` while its owner stays
// in scope; it cannot be stored, returned, captured, cast or
// passed to Cat code, so the pointer can never be laundered
// into a safe value (for example through `USize`).
bool isRawBorrowTypeName(const std::string& name) {
    return name == "CStr" || name == "Bytes" || name == "MutBytes";
}

bool containsRawBorrowType(const ResolvedType& type) {
    if (isRawBorrowTypeName(type.name)) {
        return true;
    }
    if (type.name == "Fn") {
        return false; // a signature, not stored storage
    }
    for (const ResolvedType& param : type.params) {
        if (containsRawBorrowType(param)) {
            return true;
        }
    }
    return false;
}

std::string rawBorrowConfinementMessage(const std::string& action) {
    return "A confined raw borrow (`raw CStr`, `raw Bytes` or "
        "`raw MutBytes`) cannot " + action +
        ": it points into its owner's storage and exists only "
        "as the payload of `text.as_c_str()` or the value of "
        "`bytes.as_bytes()` / `bytes.as_mut_bytes()`, passed "
        "directly to a matching `foreign c` parameter inside "
        "`raw { }` while the owner stays in scope. Hint: "
        "produce the borrow at the foreign call site and pass "
        "it there; keep the owner itself (`Str` / `String` / "
        "`Vec[UInt8]` / `Span[UInt8]`) everywhere else.";
}

bool hasBorrowedStorageType(const ResolvedType& type) {
    if (type.isView() || !type.scopeName.empty() || !type.viewScope.empty() || type.name == "Span") {
        return true;
    }
    if (canonicalTypeName(type.name) == "Fn") {
        // A closure signature is not stored storage (see
        // typeContainsBorrowedStorage): a `ref` parameter or
        // result is a view passed at call time, the stored
        // value is the owned fat pointer.
        return false;
    }
    return std::any_of(type.params.begin(), type.params.end(), hasBorrowedStorageType);
}

std::string stringOwnershipHint(const ResolvedType& expected, const ResolvedType& actual) {
    const std::string expectedName = canonicalTypeName(expected.name);
    const std::string actualName = canonicalTypeName(actual.name);
    if (expectedName == "String" && actualName == "Str") {
        return ". Hint: use `str.to_string()` when an owned copy is required.";
    }
    if (expectedName == "Str" && actualName == "String") {
        return ". Hint: call `value.as_str()` for a borrowed view and keep the owner in scope for the whole use.";
    }
    return {};
}

std::string mismatchHint(const ResolvedType& expected, const ResolvedType& actual,
                         const std::string& alternative) {
    if (const std::string ownership = stringOwnershipHint(expected, actual);
        !ownership.empty()) {
        // stringOwnershipHint carries its own leading period; the
        // mismatch message already ends with one.
        return ownership.substr(1);
    }
    return " Hint: make this value `" + expected.describeDiagnostic() + "`, or " +
        alternative + ".";
}

std::string integerRangeHint(const std::string& typeName) {
    // Exact bounds, written out: 128-bit bounds do not fit any
    // host integer the compiler can print with std::to_string.
    static const std::pair<const char*, const char*> ranges[] = {
        {"Int8", "-128 to 127"},
        {"Int16", "-32768 to 32767"},
        {"Int32", "-2147483648 to 2147483647"},
        {"Int64", "-9223372036854775808 to 9223372036854775807"},
        {"Int128", "-170141183460469231731687303715884105728 to "
                   "170141183460469231731687303715884105727"},
        {"UInt8", "0 to 255"},
        {"UInt16", "0 to 65535"},
        {"UInt32", "0 to 4294967295"},
        {"UInt64", "0 to 18446744073709551615"},
        {"UInt128", "0 to 340282366920938463463374607431768211455"},
    };
    for (const auto& [name, range] : ranges) {
        if (typeName == name) {
            return " Hint: `" + typeName + "` holds " + range +
                "; use a literal inside that range, or a wider target type.";
        }
    }
    return {};
}

std::string memberListHint(const std::string& ownerName, const std::string& kind,
                           const std::vector<std::string>& names,
                           const std::string& addFix) {
    if (names.empty()) {
        return " Hint: '" + ownerName + "' declares no " + kind + "; " + addFix + ".";
    }
    std::string list;
    const size_t shown = std::min<size_t>(names.size(), 8);
    for (size_t i = 0; i < shown; ++i) {
        if (i > 0) {
            list += (i + 1 == shown && names.size() == shown) ? " and " : ", ";
        }
        list += "'" + names[i] + "'";
    }
    if (names.size() > shown) {
        list += ", and " + std::to_string(names.size() - shown) + " more";
    }
    return " Hint: '" + ownerName + "' has " + kind + " " + list +
        "; check the spelling, or " + addFix + ".";
}

std::string argumentCountHint(const std::string& calleeName,
                              const std::vector<ResolvedType>& paramTypes) {
    std::string params;
    for (size_t i = 0; i < paramTypes.size(); ++i) {
        if (i > 0) params += ", ";
        params += paramTypes[i].describeDiagnostic();
    }
    return ". Hint: '" + calleeName + "' takes (" + params + "); pass exactly " +
        std::to_string(paramTypes.size()) +
        (paramTypes.size() == 1 ? " argument." : " arguments.");
}

void inheritMaybeStrViewScope(ResolvedType& maybeType, const ResolvedType& sourceType) {
    if (isBorrowedStrMaybeType(maybeType) &&
        maybeType.params.front().isView() &&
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
    // An owned closure (`move` capture) is a fat pointer whose
    // environment drops exactly once, exactly like a shape
    // field or a Vec element holding one: the tuple slot owns
    // it, projection calls borrow it, and the tuple drop glue
    // releases the environment. A borrow-capture closure is a
    // view and stays rejected above; other owned fields
    // (String, Vec) keep the plain-field rule.
    if (type.name == "Fn" && type.isOwned()) {
        return true;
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
    if (type.name == "CStr" || type.name == "Bytes" ||
        type.name == "MutBytes" || type.name == "OwnedCStr" ||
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

bool expressionReturnsBorrowFromOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr);

bool isOwnedTemporaryExpression(const SemanticAnalyzer& sema, const Expr* expr) {
    const auto* type = sema.lookupExprType(expr);
    if (!type || !type->isOwned() || sema.isPlaceExpression(expr) ||
        isStaticStringLiteral(expr)) {
        return false;
    }
    // A projection out of borrowed storage names the owner's
    // element, not a temporary's: `arena.get(id)[0]` is the Map
    // stored in the arena payload, `pool.get(id).items` and
    // `values.span(0, 1)[0]` likewise, so a borrowing method on
    // the projection (`arena.get(id)[0].get(ref key)`) borrows
    // from the named owner the provenance tracking already
    // guards, exactly as binding the span/ref first would. The
    // projection is a temporary only when the borrow it projects
    // from itself borrows an owned temporary
    // (`make_arena().get(id)[0]`, `make_values().span()[0]`).
    const Expr* object = nullptr;
    if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        object = member->object.get();
    } else if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        object = index->object.get();
    }
    if (object) {
        const auto* objectType = sema.lookupExprType(object);
        if (objectType && hasBorrowedStorageType(*objectType) &&
            !expressionReturnsBorrowFromOwnedTemporary(sema, object)) {
            return false;
        }
    }
    return true;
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
    // The receiver is source 0 of the return may-set: a
    // multi-source method that may borrow its receiver
    // counts exactly like a receiver-only one here.
    const bool returnsBorrowFromReceiver = method->viewReturnFromReceiver ||
        method->function.viewReturnSourceIncludes(0) ||
        (method->function.scopeReturnSourceParam.has_value() && *method->function.scopeReturnSourceParam == SIZE_MAX);
    return returnsBorrowFromReceiver && isOwnedTemporaryExpression(sema, receiver);
}

bool expressionReturnsBorrowFromOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr);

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
        // A borrow-carrier temporary (`h.result_ref()` passed
        // straight into `pass_result(...)`) is not the owner:
        // the borrow it carries points at a named owner the
        // provenance tracking already guards, so forwarding it
        // by value is the same program as binding it first.
        // Only a carrier that itself borrows from an owned
        // temporary (`make_holder().result_ref()`) still
        // counts, through the recursion.
        const ResolvedType* argType = sema.lookupExprType(call->args[i].get());
        if (argType && hasBorrowedStorageType(*argType) &&
            !expressionReturnsBorrowFromOwnedTemporary(sema, call->args[i].get())) {
            continue;
        }
        // A method's may-set counts `self` as source 0, so
        // explicit argument i is source i + 1; a free
        // function's argument i is source i. Any source in
        // the set naming this temporary counts.
        const size_t sourceIndex =
            method && method->function.receiverType.has_value()
                ? i + 1
                : i;
        const bool signatureReturnsBorrowFromArg = signature &&
            (signature->viewReturnSourceIncludes(sourceIndex) ||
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
             method->function.viewReturnSourceIncludes(0) ||
             (method->function.scopeReturnSourceParam.has_value() &&
              *method->function.scopeReturnSourceParam == SIZE_MAX));
        if (returnsBorrowFromReceiver && member &&
            expressionReturnsBorrowFromOwnedTemporary(sema, member->object.get())) {
            return true;
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            const size_t sourceIndex =
                method.has_value() &&
                        method->function.receiverType.has_value()
                    ? i + 1
                    : i;
            const bool returnsBorrowFromArg =
                (signature &&
                 (signature->viewReturnSourceIncludes(sourceIndex) ||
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
    if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        // An operator carrier borrows exactly the operands
        // its (possibly specialized) may-set names: a
        // temporary operand outside the set is destroyed
        // without dangling the result.
        const FunctionSignature* signature =
            sema.lookupOperatorSignature(expr);
        if (!signature) {
            return false;
        }
        const Expr* operands[2] = {binary->left.get(),
                                   binary->right.get()};
        for (size_t i = 0; i < 2; ++i) {
            if (!signature->viewReturnSourceIncludes(i)) {
                continue;
            }
            if (isOwnedTemporaryExpression(sema, operands[i]) ||
                expressionReturnsBorrowFromOwnedTemporary(
                    sema, operands[i])) {
                return true;
            }
        }
        return false;
    }
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        return blockTailReturnsBorrowFromOwnedTemporary(
                   sema, ifExpr->thenBlock.get()) ||
            blockTailReturnsBorrowFromOwnedTemporary(
                sema, ifExpr->elseBlock.get());
    }
    if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
        return std::any_of(
            pick->branches.begin(), pick->branches.end(),
            [&](const PickBranch& branch) {
                return blockTailReturnsBorrowFromOwnedTemporary(
                    sema, branch.body.get());
            });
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
    if (canonicalTypeName(type.name) == "Fn") {
        // A closure signature is call-time, not stored
        // storage: `fn() -> Anchor[T]` holds no Anchor in
        // the payload slot, exactly like the Arena payload
        // rule for `fn` signatures.
        return false;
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
    if (base == "Span" || isRawBorrowTypeName(base) ||
        isRawAddressTypeName(base)) {
        return false;
    }
    if (base == "Fn") {
        // Owned closure value; do not recurse into the
        // signature, whose `ref`/`Str` parameters and
        // result are views at call time, not stored
        // storage (`Anchor[fn() -> ref Pool[T, N]]`).
        // A view Fn (borrow capture) was rejected by the
        // isView check above.
        return true;
    }
    return std::all_of(type.params.begin(), type.params.end(), isAnchorPayloadTypeAllowed);
}

std::string anchorPayloadTypeError(const ResolvedType& type) {
    if (containsAnchorPayload(type)) {
        return "Anchor.new(...) cannot store payload type `" + type.describeDiagnostic() +
            "` because it contains a nested Anchor; dropping the outer Anchor does not recursively destroy its payload. Recursive Anchor payload destruction is not supported.";
    }
    if (canonicalTypeName(type.name) == "Str") {
        return "Anchor.new(...) cannot store borrowed Str view `" + type.describeDiagnostic() +
            "`. Hint: create owned text with `view.to_string()` before anchoring it.";
    }
    return "Anchor.new(...) requires an owned payload with stable ownership. " +
        type.describeDiagnostic() + " cannot be anchored directly. Hint: pass an owned value; for text, use `view.to_string()`.";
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

std::string typedExternalRawRequirementMessage(const Expr* callee) {
    if (describeCalleeExpr(callee) == "errno") {
        return "Builtin `errno()` may only be called inside a "
            "`raw { }` block, immediately after the failing foreign "
            "call in the same block, before any other foreign call "
            "can overwrite the code. Hint: capture it in the "
            "wrapper, for example `raw { fd = open(p, flags, mode) "
            "code = errno() }`, and report the code through the "
            "wrapper's `Result`.";
    }
    return "Foreign call '" + describeCalleeExpr(callee) +
        "' may only be called inside a `raw { }` block, wrapped by a "
        "safe Cat function. Hint: move the call into `raw { ... }` "
        "inside a wrapper whose signature stays safe.";
}

ResolvedType asViewType(const ResolvedType& base, const std::string& viewKind) {
    ResolvedType adapted = base;
    adapted.viewKind = viewKind;
    adapted.viewScope = base.viewScope;
    adapted.category = viewKind.empty() ? base.category : TypeCategory::View;
    return adapted;
}

} // namespace sema_detail

std::string SemanticAnalyzer::undefinedNameHint(const std::string& name) {
    // No name is special here: a word outside the keyword
    // vocabulary is an ordinary identifier (F-LEX-11), so an
    // undefined one gets the same tutor as any other.
    // Visible names, innermost scope first; sorted before scoring
    // so the suggestion never depends on hash iteration order.
    std::vector<std::string> candidates;
    for (Scope* scope = scopes.currentScope(); scope != nullptr;
         scope = scope->parent) {
        for (const auto& [candidate, symbol] : scope->symbols) {
            if (symbol && symbol->kind != SymbolKind::Module &&
                candidate != name) {
                candidates.push_back(candidate);
            }
        }
    }
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()),
                     candidates.end());
    const auto distance = [](const std::string& a, const std::string& b) {
        std::vector<size_t> row(b.size() + 1);
        for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
        for (size_t i = 1; i <= a.size(); ++i) {
            size_t diagonal = row[0];
            row[0] = i;
            for (size_t j = 1; j <= b.size(); ++j) {
                const size_t above = row[j];
                row[j] = std::min({row[j] + 1, row[j - 1] + 1,
                                   diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
                diagonal = above;
            }
        }
        return row[b.size()];
    };
    std::string best;
    size_t bestDistance = 3; // suggest only within edit distance 2
    for (const std::string& candidate : candidates) {
        const size_t d = distance(name, candidate);
        if (d < bestDistance) {
            bestDistance = d;
            best = candidate;
        }
    }
    if (!best.empty()) {
        return ". Hint: did you mean '" + best + "'? Names are case-sensitive.";
    }
    return ". Hint: check the spelling; a variable must be declared with "
           "`val` or `var` before this use, and a function or type from "
           "another module must be `share`d there and imported by name.";
}

} // namespace claw::frontend
