#pragma once

// A range literal with literal bounds (`0..3`, `-2..=2`,
// `'a'..'d'`) whose bounds prove it non-empty: a scan over it
// always enters its body, exactly like a scan over an
// `Array[T, N]` with N > 0. Definite assignment, carrier-rebind
// kill, and the MIR borrow gate all share this one predicate so
// the three passes cannot disagree about must-enter scans. Any
// non-literal bound (a variable, a call, arithmetic) proves
// nothing here and stays maybe-empty.

#include "claw_frontend/ast/ast.h"

#include <optional>
#include <string>
#include <utility>

namespace claw::frontend {

namespace range_literal_detail {

// A literal bound as (negative, decimal magnitude without leading
// zeros), compared as text so Int128/USize extremes cannot
// overflow the proof.
inline std::optional<std::pair<bool, std::string>> literalBound(
    const Expr* expr) {
    if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
        if (unary->op != "-") {
            return std::nullopt;
        }
        const auto inner = literalBound(unary->operand.get());
        if (!inner.has_value() || inner->second == "0") {
            return inner;
        }
        return std::pair<bool, std::string>{!inner->first, inner->second};
    }
    if (const auto* integer = dynamic_cast<const IntExpr*>(expr)) {
        const std::string& text = integer->value;
        if (text.empty() ||
            text.find_first_not_of("0123456789") != std::string::npos) {
            return std::nullopt;
        }
        const size_t first = text.find_first_not_of('0');
        return std::pair<bool, std::string>{
            false, first == std::string::npos ? "0" : text.substr(first)};
    }
    if (const auto* character = dynamic_cast<const CharExpr*>(expr)) {
        return std::pair<bool, std::string>{
            false, std::to_string(character->value)};
    }
    return std::nullopt;
}

inline int compareBounds(const std::pair<bool, std::string>& left,
                         const std::pair<bool, std::string>& right) {
    if (left.first != right.first) {
        return left.first ? -1 : 1;
    }
    int magnitude = 0;
    if (left.second.size() != right.second.size()) {
        magnitude = left.second.size() < right.second.size() ? -1 : 1;
    } else if (left.second != right.second) {
        magnitude = left.second < right.second ? -1 : 1;
    }
    return left.first ? -magnitude : magnitude;
}

} // namespace range_literal_detail

// True only for a `start..end` / `start..=end` literal that
// provably yields at least one item, a `vec[...]` literal with
// at least one element, or a non-empty string literal: a scan
// over any of these always enters its body, exactly like a scan
// over an `Array[T, N]` with N > 0 (the Array case is read off
// the iterable type by the callers). A `Span` iterable proves
// nothing here: its type carries no length, so a scan over a
// span stays maybe-empty even when the span came from an Array.
// Element expressions that diverge or abort never reach the
// scan, so definite assignment after it stays sound.
inline bool scanIterableLiteralMustEnter(const Expr* expr);

inline bool rangeLiteralIsNonEmpty(const Expr* expr) {
    const auto* range = dynamic_cast<const BinaryExpr*>(expr);
    if (!range || (range->op != ".." && range->op != "..=")) {
        return false;
    }
    const auto start = range_literal_detail::literalBound(range->left.get());
    const auto end = range_literal_detail::literalBound(range->right.get());
    if (!start.has_value() || !end.has_value()) {
        return false;
    }
    const int order = range_literal_detail::compareBounds(*start, *end);
    return range->op == ".." ? order < 0 : order <= 0;
}

inline bool scanIterableLiteralMustEnter(const Expr* expr) {
    if (rangeLiteralIsNonEmpty(expr)) {
        return true;
    }
    if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        return array->isVec && !array->elements.empty();
    }
    if (const auto* text = dynamic_cast<const StringExpr*>(expr)) {
        return !text->value.empty();
    }
    return false;
}

} // namespace claw::frontend
