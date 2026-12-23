#include "claw_backend/codegen/direct/admission_internal.h"

#include <cctype>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <utility>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

[[noreturn]] void reject_admission(const std::string& detail) {
    throw std::runtime_error("unsupported for native compilation: " + detail);
}

std::string trim_text(std::string_view text) {
    std::size_t start = 0;
    while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start])) != 0) {
        ++start;
    }
    std::size_t end = text.size();
    while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string(text.substr(start, end - start));
}

std::string type_base_name(std::string_view type_text) {
    // Normalize first so ref[s] / ref[borrow] fold to the plain ref form.
    std::string trimmed = normalize_direct_type(type_text);
    for (const std::string_view prefix : {"ref mut ", "ref "}) {
        if (trimmed.rfind(prefix, 0) == 0) {
            trimmed = trim_text(std::string_view(trimmed).substr(prefix.size()));
            break;
        }
    }
    const std::size_t bracket = trimmed.find('[');
    if (bracket != std::string::npos) {
        trimmed = trim_text(std::string_view(trimmed).substr(0, bracket));
    }
    return trimmed;
}

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

std::string tail_segment(std::string_view text) {
    const std::size_t pos = text.rfind('.');
    return pos == std::string_view::npos ? std::string(text) : std::string(text.substr(pos + 1));
}

DirectTypeInfo require_admitted_type(
    const FunctionContext& context, std::string_view type_text, const std::string& role) {
    if (auto resolved = resolve_direct_type(context.program, type_text);
        resolved.has_value()) {
        return *resolved;
    }
    const std::string base = type_base_name(type_text);
    std::string detail = context.where() + ": " + role + " type '" + std::string(type_text) +
        "' is not supported by the native backend yet";
    // Name the staged boundary instead of a generic rejection
    // (maturity K2/K3/K5/K6/K7), including when it is nested inside
    // another type such as Anchor[Float128] or Vec[Float128].
    const std::string type_text_str(type_text);
    const auto mentions = [&](std::string_view name) {
        return base == name || type_text_str.find(name) != std::string::npos;
    };
    // Tutor contract: every boundary rejection names the cause (also when
    // nested) and the way that works today. No lifetime talk, ever.
    const auto mentionsAny = [&](std::initializer_list<std::string_view> names) {
        for (const std::string_view name : names) {
            if (mentions(name)) return true;
        }
        return false;
    };
    if (type_text_str.find("fn(") != std::string::npos) {
        detail += " (closure lowering admits a `fn(A) -> R` value with "
                  "plain and owned/aggregate borrow captures that "
                  "stay local, owned/aggregate `move` captures, "
                  "and scalar/Str parameters and a scalar/Str/Unit "
                  "return in this slice; a borrow-capture closure "
                  "that escapes its owner, owned/aggregate/"
                  "borrowed/nested fn signatures, and storing a "
                  "closure in a payload or collection are staged; a "
                  "shape/tuple field admits the same signature)"
                  ". Hint: keep the closure signature scalar/Str, "
                  "keep a borrow closure local or capture by "
                  "`move`, or use a named `fn` today";
    } else if (mentions("Float128")) {
        detail += " (Float128 is planned for v0.4 and cannot be compiled to native code yet)"
                  ". Hint: use Float64 for floating-point values today";
    } else if (mentions("Pool")) {
        detail += " (Pool[T, N] inline storage is admitted when its payload "
                  "type resolves natively, owned drop payloads included; "
                  "this payload does not, and borrowed payloads cannot "
                  "be stored)"
                  ". Hint: change the payload to a natively resolved owned "
                  "type, or use Arena[T] for a heap arena today";
    } else if (base == "Array") {
        // The Array itself is the outermost type: name its element
        // boundary, not a nested Vec/Span mention (Array[Vec[String], 1]
        // is blocked by the owned Vec element, and saying only
        // "Vec" hid which type the user wrote).
        detail += " (Array[T, N] is admitted when its element type resolves "
                  "natively, owned drop elements included; this element type "
                  "does not, and borrowed elements cannot be stored)"
                  ". Hint: change the element to a natively resolved owned "
                  "type (String, a shape, Maybe[T], Anchor[T], Arena[T], a "
                  "Vec, Pool[T, N], or a nested Array); Set/Map/Queue storage is still staged";
    } else if (base == "Span" || mentions("Span")) {
        detail += " (Span[T] is admitted when its element type resolves "
                  "natively, owned drop elements included; this element type "
                  "does not, and borrowed elements cannot be viewed as stored "
                  "elements)"
                  ". Hint: pass a Span over a natively resolved element type, "
                  "or the owning Array/Vec itself, instead of this element type";
    } else if (mentionsAny({"Vec", "Map", "Set", "Queue"})) {
        detail += " (Vec[T] is admitted when its element type resolves "
                  "natively, owned drop elements included; Set/Map/Queue "
                  "storage lowering is staged)"
                  ". Hint: use vec[...] with a natively resolved element type "
                  "(String, a shape, Maybe[T], Anchor[T], Arena[T], a nested "
                  "Vec, Pool[T, N] or Array), or Array[T, N] for a fixed-size sequence today";
    } else if (mentions("Array")) {
        detail += " (Array[T, N] is admitted when its element type resolves "
                  "natively, owned drop elements included; a nested element "
                  "here does not)"
                  ". Hint: change the nested Array element to a natively "
                  "resolved owned type, or use a shape with named fields";
    } else if (mentionsAny({"Addr", "RawPtr", "RawMut", "Fn", "CStr", "OwnedCStr"})) {
        detail += " (raw/foreign handle types are not supported yet; the PRD foreign declaration "
                  "is not implemented yet). Hint: keep the value in owned Cat types "
                  "(String, shape, Result) at this boundary for now";
    } else if (const LirShape* shape = find_direct_shape(context.program, base)) {
        detail += " (references shape declaration '" + base + "')";
        // Name the field that actually blocks admission, when findable.
        for (const LirShapeField& field : shape->fields) {
            if (field.type.find("fn(") != std::string::npos &&
                !resolve_direct_type(context.program, field.type).has_value()) {
                detail += ". Hint: field '" + base + "." + field.name + ": " +
                          field.type +
                          "' has a closure signature that is staged: a "
                          "field admits scalar/Str parameters and a "
                          "scalar/Str/Unit return today; keep the "
                          "signature scalar, or use a named `fn` today";
                break;
            }
            if (!resolve_direct_type(context.program, field.type).has_value()) {
                detail += ". Hint: field '" + base + "." + field.name + ": " + field.type +
                          "' is what blocks this shape; change that field to a "
                          "supported type";
                break;
            }
        }
    } else if (const LirChoice* choice = find_direct_choice(context.program, base)) {
        detail += " (references choice declaration '" + base + "')";
        bool named = false;
        for (const LirChoiceCase& choice_case : choice->cases) {
            for (const std::string& payload : choice_case.payloadTypes) {
                if (payload.find("fn(") != std::string::npos) {
                    detail += ". Hint: case '" + base + "." + choice_case.name +
                              "' payload '" + payload +
                              "' stores a closure, which is staged; keep "
                              "the closure in a local binding or parameter "
                              "today";
                    named = true;
                    break;
                }
                if (!resolve_direct_type(context.program, payload).has_value()) {
                    detail += ". Hint: case '" + base + "." + choice_case.name +
                              "' payload '" + payload +
                              "' is what blocks this choice; change that payload "
                              "to a supported type";
                    named = true;
                    break;
                }
            }
            if (named) break;
        }
    }
    reject_admission(detail + ".");
}

bool is_literal_type_name(std::string_view type_text) {
    return type_text == "integer literal" || type_text == "float literal";
}

void register_definition(
    FunctionContext& context, const std::string& identity, Definition definition,
    const std::string& role) {
    if (identity.empty()) {
        reject_admission(context.where() + ": " + role + " has an empty binding identity.");
    }
    if (!context.definitions.emplace(identity, std::move(definition)).second) {
        reject_admission(context.where() + ": duplicate binding identity '" + identity +
            "' for " + role + ".");
    }
}


bool definition_dominates_use(const FunctionContext& context, const Definition& definition) {
    if (definition.inline_try_binding) {
        return definition.block_index == context.block_index &&
            definition.inst_index < context.inst_index;
    }
    const bool same_block_before = definition.block_index == context.block_index &&
        (definition.kind == Definition::Kind::Binding
             ? definition.inst_index <= context.inst_index
             : definition.inst_index < context.inst_index);
    const bool dominated = context.reachable_blocks[context.block_index] &&
        context.reachable_blocks[definition.block_index] &&
        context.dominators[context.block_index].contains(definition.block_index) &&
        (definition.block_index != context.block_index || same_block_before);
    return dominated || same_block_before;
}

std::optional<Definition> lookup_definition(
    FunctionContext& context, const std::string& identity) {
    if (const auto found = context.definitions.find(identity);
        found != context.definitions.end() && context.defined_so_far.contains(identity)) {
        return found->second;
    }
    std::optional<Definition> candidate;
    for (const auto& [name, definition] : context.binding_definitions) {
        if (name != identity || !definition_dominates_use(context, definition)) {
            continue;
        }
        if (candidate.has_value()) {
            return std::nullopt;
        }
        candidate = definition;
    }
    return candidate;
}

} // namespace admission_detail
} // namespace claw::codegen::direct
