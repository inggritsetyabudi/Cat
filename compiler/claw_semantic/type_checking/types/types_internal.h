#pragma once

// Helper internal tipe/layout, dipakai bersama file types/*.cpp.
#include "claw_semantic/type_checking/types.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::frontend {

namespace types_detail {

bool contains(const std::unordered_set<std::string>& set, const std::string& value);

std::optional<size_t> parseFixedArrayLength(std::string_view text);

std::string surfaceTypeName(std::string_view name);

std::string surfaceViewPrefix(std::string_view viewKind);

size_t pointerSizeBytes(const TargetSpec& target);

size_t roundUp(size_t value, size_t align);

bool hasGenericPlaceholder(const ResolvedType& type);

bool isPlainConcreteTupleField(const ResolvedType& type);

bool isSupportedTupleField(const ResolvedType& type);

bool containsOwnedTupleValue(const ResolvedType& type);

std::string canonicalTypeKey(const ResolvedType& type);

std::optional<TypeLayoutInfo> scalarLayout(const std::string& name, size_t size, size_t align);

std::optional<TypeLayoutInfo> pointerLayout(
    const std::string& name,
    const TargetSpec& target,
    bool ffiStable,
    TypeLayoutKind kind = TypeLayoutKind::Pointer,
    AbiPassKind passKind = AbiPassKind::Direct,
    std::string repr = "claw-core");

} // namespace types_detail

} // namespace claw::frontend
