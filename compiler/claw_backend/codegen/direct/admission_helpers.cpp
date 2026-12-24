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

// A zero-size non-Unit stored type (an empty shape, or a shape of
// only Unit/zero-size fields) inside a collection or Pool is the
// one element boundary resolve_collection_element and the Pool
// payload check reject by size alone (admission_types.cpp): the
// element type itself resolves, so the generic "does not resolve"
// tutor would mislead. Name it instead. The layout of such an
// element (size, alignment, stride, drop) is not ratified yet --
// only Unit itself has the proven one-byte dummy slot -- so this
// stays a staged rejection, not a silent admission. Returns the
// innermost zero-size stored type spelling, when that is the
// blocker. Arena[Empty] is deliberately absent: it already admits
// and runs, and naming it here would reject working code.
std::optional<std::string> zero_size_stored_type(
    const DirectProgram& program, std::string_view type_text, int depth = 0) {
    if (depth > 8) {
        return std::nullopt;
    }
    std::string trimmed = trim_text(type_text);
    for (const std::string_view prefix : {"ref mut ", "ref "}) {
        if (starts_with(trimmed, prefix)) {
            trimmed = trim_text(std::string_view(trimmed).substr(prefix.size()));
            break;
        }
    }
    const std::size_t bracket = trimmed.find('[');
    if (bracket == std::string::npos || trimmed.back() != ']') {
        return std::nullopt;
    }
    const std::string base = trim_text(std::string_view(trimmed).substr(0, bracket));
    const std::string tail = tail_segment(base);
    if (tail != "Vec" && tail != "Set" && tail != "Queue" && tail != "Map" &&
        tail != "Array" && tail != "Span" && tail != "Pool") {
        return std::nullopt;
    }
    const std::string_view inner =
        std::string_view(trimmed).substr(bracket + 1, trimmed.size() - bracket - 2);
    std::vector<std::string> args;
    int bracket_depth = 0;
    int paren_depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < inner.size(); ++i) {
        const char c = inner[i];
        if (c == '[') ++bracket_depth;
        if (c == ']') --bracket_depth;
        if (c == '(') ++paren_depth;
        if (c == ')') --paren_depth;
        if (c == ',' && bracket_depth == 0 && paren_depth == 0) {
            args.push_back(trim_text(inner.substr(start, i - start)));
            start = i + 1;
        }
    }
    args.push_back(trim_text(inner.substr(start)));
    for (const std::string& arg : args) {
        if (arg.empty() || starts_with(arg, "ref ") || starts_with(arg, "ref mut ")) {
            continue;
        }
        // Array[T, N] / Pool[T, N] length literal, not a type.
        if (arg.find_first_not_of("0123456789") == std::string::npos) {
            continue;
        }
        auto resolved = resolve_direct_type(program, arg);
        if (!resolved.has_value() && arg.find('[') == std::string::npos) {
            resolved = resolve_direct_type(program, tail_segment(arg));
        }
        if (resolved.has_value() && resolved->size_bytes == 0 &&
            resolved->kind != DirectTypeKind::Unit) {
            // Display the plain type name, not the module path
            // (Queue[queue::Empty] tutors 'Empty').
            const std::size_t scope = arg.rfind("::");
            return tail_segment(scope == std::string::npos
                                    ? arg
                                    : arg.substr(scope + 2));
        }
        if (auto nested = zero_size_stored_type(program, arg, depth + 1)) {
            return nested;
        }
    }
    return std::nullopt;
}

std::string zero_size_staged_detail(const std::string& zero_size_type) {
    return " (zero-size stored type '" + zero_size_type +
           "' is staged: a stored element needs a decided layout -- "
           "size, alignment, stride, and drop -- and only Unit itself "
           "has the proven one-byte dummy-slot storage in collections "
           "today; the type itself resolves, so this is not an "
           "unresolved or borrowed element). Hint: give '" +
           zero_size_type +
           "' a stored field (for example `tag: Int32`) so each "
           "element has a layout today, or store a plain Int32/Bool "
           "element instead";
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
                  "return in this slice, stored in a field, "
                  "collection element, or payload when the closure "
                  "is owned; owned/aggregate/borrowed/nested fn "
                  "signatures are staged, and a borrow-capture "
                  "closure must stay local or capture by `move`)"
                  ". Hint: keep the closure signature scalar/Str, "
                  "keep a borrow closure local or capture by "
                  "`move`, or use a named `fn` today";
    } else if (mentions("Float128")) {
        detail += " (Float128 is planned for v0.4 and cannot be compiled to native code yet)"
                  ". Hint: use Float64 for floating-point values today";
    } else if (const auto zero_size =
                   zero_size_stored_type(context.program, type_text_str)) {
        detail += zero_size_staged_detail(*zero_size);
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
                  "Vec, Set, Map, Queue, Pool[T, N], or a nested Array)";
    } else if (base == "Span" || mentions("Span")) {
        detail += " (Span[T] is admitted when its element type resolves "
                  "natively, owned drop elements included; this element type "
                  "does not, and borrowed elements cannot be viewed as stored "
                  "elements)"
                  ". Hint: pass a Span over a natively resolved element type, "
                  "or the owning Array/Vec itself, instead of this element type";
    } else if (mentionsAny({"Vec", "Map", "Set", "Queue"})) {
        detail += " (Vec[T]/Set[T]/Queue[T] and Map[K, V] are admitted "
                  "when their element/key/value types resolve natively, "
                  "owned drop elements included, and a Set element / Map "
                  "key additionally needs Hash and Equal at its "
                  "operations; this element/key/value type does not "
                  "resolve, and borrowed elements cannot be stored)"
                  ". Hint: use a natively resolved owned element type "
                  "(String, a shape, Maybe[T], Anchor[T], Arena[T], a nested "
                  "Vec/Set/Map/Queue, Pool[T, N] or Array) today";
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
        for (std::size_t fi = 0; fi < shape->fields.size(); ++fi) {
            const LirShapeField& field = shape->fields[fi];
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
            const auto field_info =
                resolve_direct_type(context.program, field.type);
            if (!field_info.has_value()) {
                if (const auto zero_size =
                        zero_size_stored_type(context.program, field.type)) {
                    detail += ". Hint: field '" + base + "." + field.name +
                              ": " + field.type + "' stores" +
                              zero_size_staged_detail(*zero_size);
                    break;
                }
                detail += ". Hint: field '" + base + "." + field.name + ": " + field.type +
                          "' is what blocks this shape; change that field to a "
                          "supported type";
                break;
            }
            // The field resolves alone but the declared shape
            // layout disagrees with its native size/alignment
            // (e.g. a frontend still laying Set/Map/Queue out
            // as an 8-byte handle while the backend buffer
            // header is 24 bytes): name that field instead of
            // leaving the shape rejection unexplained.
            if (!shape->isViewShape && shape->layout.has_value() &&
                !shape->layout->isTemplate &&
                fi < shape->layout->fields.size() &&
                (shape->layout->fields[fi].sizeBytes != field_info->size_bytes ||
                 shape->layout->fields[fi].alignBytes != field_info->align_bytes)) {
                detail += ". Hint: field '" + base + "." + field.name + ": " + field.type +
                          "' is what blocks this shape; its declared layout (" +
                          std::to_string(shape->layout->fields[fi].sizeBytes) +
                          " bytes) disagrees with the native layout (" +
                          std::to_string(field_info->size_bytes) +
                          " bytes); align the frontend layout for that "
                          "field type with the backend";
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
                    if (const auto zero_size =
                            zero_size_stored_type(context.program, payload)) {
                        detail += ". Hint: case '" + base + "." +
                                  choice_case.name + "' payload '" + payload +
                                  "' stores" +
                                  zero_size_staged_detail(*zero_size);
                        named = true;
                        break;
                    }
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
