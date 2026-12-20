#include "backend/codegen/direct/admission.h"

#include "semantic/type_checking/numeric_literals.h"
#include "frontend/lexer/literal_escapes.h"

#include <cctype>

namespace claw::codegen::direct {
using namespace claw::frontend;

bool is_signed_direct_integer_type(std::string_view normalized_type) {
    return normalized_type == "Int8" || normalized_type == "Int16" ||
        normalized_type == "Int32" || normalized_type == "Int64" ||
        normalized_type == "Int128";
}

bool is_unsigned_direct_integer_type(std::string_view normalized_type) {
    return normalized_type == "UInt8" || normalized_type == "UInt16" ||
        normalized_type == "UInt32" || normalized_type == "UInt64" ||
        normalized_type == "UInt128" || normalized_type == "USize";
}

bool is_direct_integer_type(std::string_view normalized_type) {
    return is_signed_direct_integer_type(normalized_type) ||
        is_unsigned_direct_integer_type(normalized_type) || normalized_type == "Char";
}

bool is_direct_floating_type(std::string_view normalized_type) {
    return normalized_type == "Float32" || normalized_type == "Float64";
}

// Array[T, N]/Vec[T]/Span[T] element boundary, mirroring sema: plain scalars
// (Bool, Char, integer widths, USize, Float32/Float64) plus the
// plain arena handle Id[T].
bool is_direct_plain_scalar_type(std::string_view normalized_type) {
    return normalized_type == "Bool" || is_direct_integer_type(normalized_type) ||
        is_direct_floating_type(normalized_type) ||
        (normalized_type.size() > 4 &&
         normalized_type.substr(0, 3) == "Id[" &&
         normalized_type.back() == ']');
}

unsigned direct_integer_bit_width(std::string_view normalized_type) {
    if (normalized_type == "Bool") return 1;
    if (normalized_type == "Int8" || normalized_type == "UInt8") return 8;
    if (normalized_type == "Int16" || normalized_type == "UInt16") return 16;
    if (normalized_type == "Char" || normalized_type == "Int32" || normalized_type == "UInt32") {
        return 32;
    }
    if (normalized_type == "Int64" || normalized_type == "UInt64" || normalized_type == "USize") {
        return 64;
    }
    if (normalized_type == "Int128" || normalized_type == "UInt128") return 128;
    return 0;
}

std::string binding_identity(std::string_view binding_key, std::string_view name) {
    return binding_key.empty() ? std::string(name) : std::string(binding_key);
}

bool is_integer_literal_text(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    std::size_t index = 0;
    if (text.front() == '-') {
        if (text.size() == 1) {
            return false;
        }
        index = 1;
    }
    if (index >= text.size() || std::isdigit(static_cast<unsigned char>(text[index])) == 0) {
        return false;
    }
    for (; index < text.size(); ++index) {
        const char c = text[index];
        if (std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '_') {
            return false;
        }
    }
    return true;
}

bool is_string_literal_text(std::string_view text) {
    return text.size() >= 2 && text.front() == '"' && text.back() == '"';
}

std::optional<std::string> decode_string_literal_text(std::string_view text) {
    if (!is_string_literal_text(text)) {
        return std::nullopt;
    }
    const auto decoded = literal_escapes::decodeStringContent(text.substr(1, text.size() - 2));
    if (!decoded.valid()) {
        return std::nullopt;
    }
    return decoded.value;
}

std::optional<IntegerLiteralValue> parse_integer_literal_value(std::string_view text) {
    if (!is_integer_literal_text(text)) {
        return std::nullopt;
    }
    IntegerLiteralValue value;
    std::string_view magnitude_text = text;
    if (magnitude_text.front() == '-') {
        value.negative = true;
        magnitude_text.remove_prefix(1);
    }
    const auto parsed = numeric_literals::parseIntegerLiteralText(std::string(magnitude_text));
    if (!parsed.valid) {
        return std::nullopt;
    }
    value.magnitude = parsed.magnitude;
    return value;
}

bool integer_literal_fits_type(
    const IntegerLiteralValue& value, std::string_view normalized_type) {
    const unsigned width = direct_integer_bit_width(normalized_type);
    if (width == 0) {
        return false;
    }
    // Decimal magnitude comparison against the exact bound for the width.
    std::string bound;
    if (is_signed_direct_integer_type(normalized_type) || normalized_type == "Char") {
        static const std::unordered_map<unsigned, std::pair<std::string, std::string>> bounds = {
            {8, {"127", "128"}},
            {16, {"32767", "32768"}},
            {32, {"2147483647", "2147483648"}},
            {64, {"9223372036854775807", "9223372036854775808"}},
            {128, {"170141183460469231731687303715884105727",
                   "170141183460469231731687303715884105728"}},
        };
        const auto found = bounds.find(width);
        if (found == bounds.end()) {
            return false;
        }
        bound = value.negative ? found->second.second : found->second.first;
    } else {
        if (value.negative) {
            return value.magnitude == "0";
        }
        static const std::unordered_map<unsigned, std::string> bounds = {
            {8, "255"},
            {16, "65535"},
            {32, "4294967295"},
            {64, "18446744073709551615"},
            {128, "340282366920938463463374607431768211455"},
        };
        const auto found = bounds.find(width);
        if (found == bounds.end()) {
            return false;
        }
        bound = found->second;
    }
    std::string magnitude = value.magnitude;
    const std::size_t first_nonzero = magnitude.find_first_not_of('0');
    magnitude = first_nonzero == std::string::npos ? "0" : magnitude.substr(first_nonzero);
    if (magnitude.size() != bound.size()) {
        return magnitude.size() < bound.size();
    }
    return magnitude <= bound;
}

bool is_float_literal_text(std::string_view text) {
    // Exponent literals without a dot or sign (0e9999_Float64, 1e2) are
    // alphanumeric, so an integer-text pre-check would misclassify them;
    // isValidFloatLiteralText already requires a fraction or exponent.
    if (text.empty()) {
        return false;
    }
    std::string_view unsigned_text = text;
    if (unsigned_text.front() == '-') {
        unsigned_text.remove_prefix(1);
    }
    if (unsigned_text.empty() ||
        std::isdigit(static_cast<unsigned char>(unsigned_text.front())) == 0) {
        return false;
    }
    const auto parts = numeric_literals::splitNumericLiteralText(std::string(unsigned_text));
    return numeric_literals::isValidFloatLiteralText(parts.magnitude);
}

std::optional<std::pair<std::uint64_t, unsigned>> float_literal_bits(
    std::string_view text, std::string_view normalized_type) {
    if (!is_direct_floating_type(normalized_type)) {
        return std::nullopt;
    }
    bool negative = false;
    std::string_view unsigned_text = text;
    if (!unsigned_text.empty() && unsigned_text.front() == '-') {
        negative = true;
        unsigned_text.remove_prefix(1);
    }
    std::string magnitude =
        numeric_literals::splitNumericLiteralText(std::string(unsigned_text)).magnitude;
    if (const auto integer = numeric_literals::parseIntegerLiteralText(std::string(unsigned_text));
        integer.valid) {
        magnitude = integer.magnitude;
    }
    const auto parsed =
        numeric_literals::parseFloatLiteralTarget(magnitude, std::string(normalized_type));
    if (!parsed.has_value()) {
        return std::nullopt;
    }
    std::uint64_t bits = parsed->bits;
    if (negative) {
        bits |= parsed->bitWidth == 32 ? (std::uint64_t{1} << 31) : (std::uint64_t{1} << 63);
    }
    return std::pair{bits, parsed->bitWidth};
}


} // namespace claw::codegen::direct
