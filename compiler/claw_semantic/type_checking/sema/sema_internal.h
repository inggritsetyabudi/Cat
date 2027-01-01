#pragma once

// Helper internal analisis semantik, dipakai bersama file sema/*.cpp.
#include "claw_semantic/type_checking/sema.h"

#include <cstddef>
#include <optional>
#include <string>
#include <memory>
#include <string_view>

namespace claw::frontend {

struct BlockStmt;
struct CallExpr;
struct Expr;
struct PickPattern;
struct TypeNode;

namespace sema_detail {

// Resolution state one analyzeCallExpr call accumulates while
// it classifies the callee (sema_calls.cpp), then reads back
// when it checks the resolved signature
// (sema_resolved_calls.cpp); the ident-callee classification
// lives in sema_ident_calls.cpp. Split out in the i49
// modular lane; field order and defaults are the original
// locals of analyzeCallExpr.
struct CallResolutionState {
    const FunctionSignature* signature = nullptr;
    std::optional<MethodSignature> methodSignature;
    bool externalCall = false;
    bool opaqueExternalCall = false;
    bool skipCalleeAnalysis = false;
    std::string opaqueExternalCallee;
    // Arena method context for tutor argument diagnostics.
    std::string arenaMethodName;
    std::optional<ResolvedType> arenaReceiverType;
    // Vec growth method context, same purpose.
    std::string vecMethodName;
    std::optional<ResolvedType> vecReceiverType;
    // Set/Map key-lookup method context (`get`/`get_mut`/
    // `contains`/`remove`): the key argument is exactly
    // `ref K`, read-only, so tutor argument diagnostics name
    // that form instead of a bare type mismatch.
    std::string keyLookupMethodName;
    std::optional<ResolvedType> keyLookupReceiverType;
};


ResolvedType makePlainType(const std::string& name);
ResolvedType makeOwnedType(const std::string& name);
ResolvedType makeStrViewType();
bool isUSizeRangeType(const ResolvedType& type);
bool isSupportedFixedArrayType(const ResolvedType& type);
bool isBorrowedStrMaybeType(const ResolvedType& type);
bool isBorrowedSpanMaybeType(const ResolvedType& type);
bool isBorrowedArenaResultType(const ResolvedType& type);
bool hasBorrowedStorageType(const ResolvedType& type);
bool isRawBorrowTypeName(const std::string& name);
bool containsRawBorrowType(const ResolvedType& type);
std::string rawBorrowConfinementMessage(const std::string& action);
std::string stringOwnershipHint(const ResolvedType& expected, const ResolvedType& actual);
// Tutor tail for a type mismatch, in the " Hint: ..." form the
// diagnostic formatter splits into an `= help:` line. The
// String/Str ownership tutor wins when it applies; otherwise the
// caller names the alternative fix (change the declared type, the
// return type, ...) so the help teaches both legal directions.
std::string mismatchHint(const ResolvedType& expected, const ResolvedType& actual,
                         const std::string& alternative);
// " Hint: `Int32` holds -2147483648 to 2147483647; ..." for an
// integer literal that does not fit its target type; empty for
// non-integer targets.
std::string integerRangeHint(const std::string& typeName);
// " Hint: 'Point' has fields 'x' and 'y'; check the spelling, or
// add the field to 'Point'." (kind is "fields" or "variants").
std::string memberListHint(const std::string& ownerName, const std::string& kind,
                           const std::vector<std::string>& names,
                           const std::string& addFix);
// " Hint: 'add' takes (Int32, Int32); pass exactly 2 arguments."
std::string argumentCountHint(const std::string& calleeName,
                              const std::vector<ResolvedType>& paramTypes);
void inheritMaybeStrViewScope(ResolvedType& maybeType, const ResolvedType& sourceType);
bool isPlainTupleDestructuringField(const ResolvedType& type);
bool isSupportedTupleDestructuringField(const ResolvedType& type);
bool hasNestedTuplePattern(const PickPattern* pattern);
std::optional<size_t> parseTupleProjectionIndex(std::string_view text);
bool startsWithUppercase(const std::string& name);
bool startsWithLowercase(const std::string& name);
bool isRawAddressTypeName(const std::string& name);
bool isRuntimePrintableType(const ResolvedType& type);
std::string describeCalleeExpr(const Expr* expr);
// Arena final static spelling, encoded by the parser (see
// encodeTypeAsExpr): `Arena[T].member(...)` is
// Call(Member(Index(Ident("Arena"), encode(T)), member)) and the
// untyped legacy spelling is Call(Member(Ident("Arena"), member)).
// arenaStaticCall matches both and reports the head name ("Arena" or
// "Id"), the member, and the encoded payload type expression
// (nullptr for the untyped spelling).
bool arenaStaticCall(
    const Expr* callee,
    std::string& headName,
    std::string& memberName,
    const Expr*& payloadExpr);
bool isArenaNewCall(const Expr* callee);
// Decode a parser-encoded type expression back into a TypeNode;
// nullptr when the expression is not a type encoding.
std::unique_ptr<TypeNode> decodeTypeExpr(const Expr* expr);
// The head identifier of an associated-call callee
// (`Char.from`, `Arena[T].new`), or nullptr. Sema uses it to
// tell a builtin head from a same-named variable (builtin type
// names are case-insensitive, variables may share the spelling)
// and to rewrite a resolved builtin head to its canonical name
// for every later pass.
IdentExpr* builtinHeadIdent(Expr* callee);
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
// Builtin stdlib contracts of PRD section 22 point 3.
bool isBuiltinContractName(const std::string& name);
// Tutor for the builtin types with no canonical Show/Default
// (`Id`/`Arena`/`Pool` by design, `Set`/`Map`/`Queue` Show
// staged with the `scan`/`len()` tutor, including nested
// inside a showing container): empty for every other type, so
// callers fall back to the derive/implements hint those types
// can use.
std::string builtinNoShowDefaultHint(const ResolvedType& type,
                                     const std::string& contract);
// Tutor tail for a type with no `Hash`/`Equal` (ratified design decision,
// 2026-12-24): Float is excluded by design, a choice derives
// neither (manual `implements` only), a shape derives both
// field by field, and every other builtin is wrapped in a
// shape with a manual implementation.
std::string hashEqualTutorHint(const ResolvedType& type,
                               const std::string& contract);
std::unique_ptr<TypeNode> cloneTypeNode(const TypeNode& type);

} // namespace sema_detail

} // namespace claw::frontend
