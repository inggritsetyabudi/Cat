#pragma once

// Helper internal ownership checker, dipakai bersama file ownership/*.cpp.
#include "claw_ownership/ownership.h"

#include <optional>
#include <string>
#include <string_view>

namespace claw::frontend {

struct Expr;

namespace ownership_detail {

bool isDefinitelyInitialized(StorageState state);

// Compile-time-known Bool condition (literal, or `not` of one):
// the same boundary the dead-code unreachable-branch warning
// uses. Definite assignment trusts it, so `if true { x = 1 }`
// initializes `x` for every later use (ratified design decision, 2026-12-22).
std::optional<bool> literalBoolCondition(const Expr* expr);

bool isBorrowedStrMaybeType(const ResolvedType& type);

bool isBorrowedSpanMaybeType(const ResolvedType& type);
bool isBorrowedArenaResultType(const ResolvedType& type);

bool isBorrowCarrierType(const ResolvedType& type);

// True when a value of this type may hold a closure anywhere
// inside it (the type itself, a container element, a payload).
bool typeContainsFn(const ResolvedType& type);

// Structured may-live proof over one carrier's recorded
// use/kill/exit events (ownership_borrow_flow.cpp): true when
// no path from just after the statement reads the carrier
// before a kill of the exact binding.
bool carrierNoUseBeforeKill(
    const std::vector<CarrierLivenessEvent>& events,
    const std::vector<CarrierExitEvent>& exits,
    const std::unordered_map<const void*, CarrierContextInfo>& contexts,
    const std::unordered_map<const void*, CarrierAltGroup>& altGroups,
    const std::string& bindingKey, size_t stmtSequence,
    const std::vector<const void*>& stmtContext);

bool isBorrowRootType(const ResolvedType& type);

StorageState mergeStorageState(StorageState left, StorageState right);

std::string unavailableValueMessage(StorageState state, const std::string& name);

bool isIndexedPathSegment(std::string_view segment);

std::string formatBorrowTarget(const BorrowToken& token);

bool borrowPathsOverlap(const BorrowToken& left, const BorrowToken& right);

bool borrowPathIsPrefix(const BorrowToken& prefix, const BorrowToken& value);

bool borrowTokensConflict(const BorrowToken& left, const BorrowToken& right);

const BorrowToken* firstActiveBorrow(const TrackedVar& state);

bool hasActiveBorrow(const TrackedVar& state);

std::string borrowKindLabel(std::string_view viewKind);

std::string borrowConflictMessage(const BorrowToken& requested, const BorrowToken& existing);

std::string ownerMutationConflictMessage(std::string_view ownerName, const BorrowToken& existing, std::string_view action);

std::string pathMutationConflictMessage(std::string_view target, const BorrowToken& existing);

bool isArenaStaticCall(const Expr* callee);

bool isArenaNewCall(const Expr* callee);

bool isAnchorStaticConstructorCall(const Expr* callee);

void releaseBorrowTokenInStateMap(
    std::unordered_map<std::string, TrackedVar>& stateMap,
    const BorrowToken& token);

} // namespace ownership_detail

} // namespace claw::frontend
