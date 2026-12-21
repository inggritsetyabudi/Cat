#include "claw_backend/codegen/direct/admission_internal.h"

#include <optional>
#include <utility>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

// Validates one LirValue and returns its effective normalized type. An
// empty expected type means the value's own type decides (discard, runtime
// print argument, branch condition).
std::string validate_value(
    FunctionContext& context, const LirValue& value, std::string_view expected_type,
    const std::string& role) {
    const std::string expected = expected_type.empty()
        ? std::string()
        : normalize_direct_type(expected_type);
    const auto mismatch = [&](const std::string& found) {
        reject_admission(context.where() + ": " + role + " value '" + value.text +
            "' has type '" + found + "' but '" + expected + "' is required.");
    };

    if (value.isUnit || normalize_direct_type(value.type) == "Unit") {
        if (!expected.empty() && expected != "Unit") {
            mismatch("Unit");
        }
        return "Unit";
    }
    if (is_string_literal_text(value.text)) {
        if (normalize_direct_type(value.type) != "Str") {
            reject_admission(context.where() + ": " + role + " string literal '" + value.text +
                "' carries non-Str type '" + value.type + "'.");
        }
        if (!decode_string_literal_text(value.text).has_value()) {
            reject_admission(context.where() + ": " + role + " string literal '" + value.text +
                "' has an invalid escape.");
        }
        if (!expected.empty() && expected != "Str") {
            mismatch("Str");
        }
        return "Str";
    }
    if (value.text == "true" || value.text == "false") {
        if (normalize_direct_type(value.type) != "Bool") {
            reject_admission(context.where() + ": " + role + " boolean literal '" + value.text +
                "' carries non-Bool type '" + value.type + "'.");
        }
        if (!expected.empty() && expected != "Bool") {
            mismatch("Bool");
        }
        return "Bool";
    }
    if (const auto integer = parse_integer_literal_value(value.text); integer.has_value()) {
        const std::string declared = normalize_direct_type(value.type);
        if (!is_literal_type_name(value.type) && !is_direct_integer_type(declared) &&
            !is_direct_floating_type(declared)) {
            reject_admission(context.where() + ": " + role + " integer literal '" + value.text +
                "' carries unsupported type '" + value.type + "'.");
        }
        std::string effective = expected;
        if (effective.empty()) {
            effective = is_literal_type_name(value.type) ? "Int32" : declared;
        }
        if (is_direct_floating_type(effective)) {
            if (!float_literal_bits(value.text, effective).has_value()) {
                reject_admission(context.where() + ": " + role + " literal '" + value.text +
                    "' is not a valid " + effective + " constant.");
            }
            return effective;
        }
        if (!is_direct_integer_type(effective) || !integer_literal_fits_type(*integer, effective)) {
            reject_admission(context.where() + ": " + role + " integer literal '" + value.text +
                "' does not fit type '" + effective + "'.");
        }
        return effective;
    }
    if (is_float_literal_text(value.text)) {
        const std::string declared = normalize_direct_type(value.type);
        if (value.type != "float literal" && !is_direct_floating_type(declared)) {
            reject_admission(context.where() + ": " + role + " float literal '" + value.text +
                "' carries unsupported type '" + value.type + "'.");
        }
        std::string effective = expected;
        if (effective.empty()) {
            effective = value.type == "float literal" ? "Float64" : declared;
        }
        if (!is_direct_floating_type(effective) ||
            !float_literal_bits(value.text, effective).has_value()) {
            reject_admission(context.where() + ": " + role + " float literal '" + value.text +
                "' is not a valid " + effective + " constant.");
        }
        return effective;
    }
    if (starts_with(value.text, "ctrl.")) {
        reject_admission(context.where() + ": " + role + " control value '" + value.text +
            "' can only be used where control flow merges, not as a value here.");
    }
    if (is_literal_type_name(value.type)) {
        reject_admission(context.where() + ": " + role + " value '" + value.text +
            "' is not a literal but carries type '" + value.type + "'.");
    }
    require_admitted_type(context, value.type, role);
    const std::string declared = normalize_direct_type(value.type);
    const std::string identity = binding_identity(value.bindingKey, value.text);
    if (const auto definition = lookup_definition(context, identity);
        definition.has_value()) {
        if (definition->kind == Definition::Kind::PhiControl) {
            reject_admission(context.where() + ": " + role + " value '" + value.text +
                "' references a Control phi result, which has no direct value.");
        }
        if (!direct_types_compatible(declared, definition->normalized_type)) {
            reject_admission(context.where() + ": " + role + " value '" + value.text +
                "' declares type '" + declared + "' but its definition has type '" +
                definition->normalized_type + "'.");
        }
        if ((definition->kind == Definition::Kind::Ssa ||
             definition->kind == Definition::Kind::Binding) &&
            !definition_dominates_use(context, *definition)) {
            reject_admission(context.where() + ": " + role + " value '" + value.text +
                "' is not dominated by its definition.");
        }
        if (!expected.empty() && !direct_types_compatible(declared, expected)) {
            mismatch(declared);
        }
        return declared;
    }
    if (value.bindingKey.empty()) {
        if (const LirStatic* static_decl = find_direct_static(
                context.program, context.function.moduleName, value.text)) {
            const std::string static_type = normalize_direct_type(static_decl->type);
            if (!direct_types_compatible(declared, static_type)) {
                reject_admission(context.where() + ": " + role + " static value '" + value.text +
                    "' declares type '" + declared + "' but the static has type '" +
                    static_type + "'.");
            }
            if (!expected.empty() && !direct_types_compatible(declared, expected)) {
                mismatch(declared);
            }
            return declared;
        }
    }
    reject_admission(context.where() + ": " + role + " value '" + value.text +
        "' does not resolve to exactly one supported definition.");
}

} // namespace admission_detail

} // namespace claw::codegen::direct
