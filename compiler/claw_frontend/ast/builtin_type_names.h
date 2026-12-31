#pragma once

// Builtin type and contract names are case-insensitive (ratified design decision,
// 2026-12-23): `int32`, `Int32`, and `INT32` are one type, and the
// same holds for every builtin below. The compiler canonicalizes
// any spelling to the PascalCase identity in this table at parse
// time, so every later pass sees exactly one name per builtin.
// `claw fmt` writes the lowercase surface form. User-declared
// shape/choice/contract names are not in this table: they stay
// PascalCase, and import capitalization is unchanged.
//
// `Fn` and `Tuple` are deliberately absent: they are internal
// names for the `fn(A) -> R` and `(A, B)` forms and stay rejected
// by name in every casing.

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace claw::frontend {

inline constexpr std::array<std::pair<std::string_view, std::string_view>, 48>
    builtinTypeNames{{
        {"bool", "Bool"},
        {"char", "Char"},
        {"unit", "Unit"},
        {"int8", "Int8"},
        {"int16", "Int16"},
        {"int32", "Int32"},
        {"int64", "Int64"},
        {"int128", "Int128"},
        {"uint8", "UInt8"},
        {"uint16", "UInt16"},
        {"uint32", "UInt32"},
        {"uint64", "UInt64"},
        {"uint128", "UInt128"},
        {"usize", "USize"},
        {"float32", "Float32"},
        {"float64", "Float64"},
        {"float128", "Float128"},
        {"str", "Str"},
        {"string", "String"},
        {"vec", "Vec"},
        {"array", "Array"},
        {"span", "Span"},
        {"set", "Set"},
        {"map", "Map"},
        {"queue", "Queue"},
        {"result", "Result"},
        {"maybe", "Maybe"},
        {"arena", "Arena"},
        {"pool", "Pool"},
        {"id", "Id"},
        {"anchor", "Anchor"},
        {"range", "Range"},
        {"arenaerror", "ArenaError"},
        {"cstrerror", "CStrError"},
        {"cstr", "CStr"},
        {"bytes", "Bytes"},
        {"mutbytes", "MutBytes"},
        {"ownedcstr", "OwnedCStr"},
        {"addr", "Addr"},
        {"rawptr", "RawPtr"},
        {"rawmut", "RawMut"},
        {"show", "Show"},
        {"default", "Default"},
        {"hash", "Hash"},
        {"equal", "Equal"},
        {"send", "Send"},
        {"sync", "Sync"},
        {"drop", "Drop"},
    }};

inline std::string foldBuiltinName(std::string_view name) {
    std::string folded(name);
    for (char& character : folded) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return folded;
}

// The canonical PascalCase identity for a builtin spelling in any
// casing, or nothing when the name is not a builtin.
inline std::optional<std::string> canonicalBuiltinTypeName(
    std::string_view name) {
    const std::string folded = foldBuiltinName(name);
    for (const auto& [surface, canonical] : builtinTypeNames) {
        if (folded == surface) {
            return std::string(canonical);
        }
    }
    return std::nullopt;
}

// The lowercase surface form `claw fmt` writes for a builtin
// canonical identity, or nothing when the name is not a builtin.
inline std::optional<std::string> builtinTypeSurfaceName(
    std::string_view canonical) {
    for (const auto& [surface, name] : builtinTypeNames) {
        if (canonical == name) {
            return std::string(surface);
        }
    }
    return std::nullopt;
}

} // namespace claw::frontend
