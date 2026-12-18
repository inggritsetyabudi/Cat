#pragma once

// Helper internal analisis semantik, dipakai bersama file sema/*.cpp.
#include "semantic/type_checking/sema.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace claw::frontend {

struct BlockStmt;
struct CallExpr;
struct Expr;
struct PickPattern;

namespace sema_detail {

ResolvedType makePlainType(const std::string& name);
ResolvedType makeOwnedType(const std::string& name);
ResolvedType makeStrViewType();
bool isInt32RangeType(const ResolvedType& type);
bool isSupportedFixedArrayType(const ResolvedType& type);
bool isBorrowedStrMaybeType(const ResolvedType& type);
bool hasBorrowedStorageType(const ResolvedType& type);
std::string stringOwnershipHint(const ResolvedType& expected, const ResolvedType& actual);
void inheritMaybeStrViewScope(ResolvedType& maybeType, const ResolvedType& sourceType);
bool isPlainTupleDestructuringField(const ResolvedType& type);
bool isSupportedTupleDestructuringField(const ResolvedType& type);
bool hasNestedTuplePattern(const PickPattern* pattern);
bool containsOwnedTupleValue(const ResolvedType& type);
std::optional<size_t> parseTupleProjectionIndex(std::string_view text);
bool startsWithUppercase(const std::string& name);
bool startsWithLowercase(const std::string& name);
bool isRawAddressTypeName(const std::string& name);
bool isRuntimePrintableType(const ResolvedType& type);
std::string describeCalleeExpr(const Expr* expr);
bool isArenaNewCall(const Expr* callee);
bool isAnchorStaticConstructorCall(const Expr* callee);
bool isStringFromCall(const Expr* callee);
bool isCharFromCall(const Expr* callee);
bool isStaticStringLiteral(const Expr* expr);
bool isOwnedTemporaryExpression(const SemanticAnalyzer& sema, const Expr* expr);
bool projectsFromOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr);
bool callsBorrowingMethodOnOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr);
bool callReturnsBorrowFromOwnedTemporaryArgument(
    const SemanticAnalyzer& sema,
    const CallExpr* call,
    const FunctionSignature* signature,
    const MethodSignature* method);
bool blockTailReturnsBorrowFromOwnedTemporary(const SemanticAnalyzer& sema, const BlockStmt* block);
bool expressionReturnsBorrowFromOwnedTemporary(const SemanticAnalyzer& sema, const Expr* expr);
bool containsAnchorPayload(const ResolvedType& type);
bool isAnchorPayloadTypeAllowed(const ResolvedType& type);
std::string anchorPayloadTypeError(const ResolvedType& type);
ResolvedType makeOpaqueExternalCallType(const Expr* callee);
std::string opaqueExternalValueUseMessage(const ResolvedType& type, const std::string& context);
std::string opaqueExternalRawRequirementMessage(const Expr* callee);
std::string typedExternalRawRequirementMessage(const Expr* callee);
ResolvedType asViewType(const ResolvedType& base, const std::string& viewKind);

} // namespace sema_detail

} // namespace claw::frontend
