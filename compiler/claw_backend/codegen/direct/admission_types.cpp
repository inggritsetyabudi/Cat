#include "claw_backend/codegen/direct/admission.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace claw::codegen::direct {
namespace {

using namespace claw::frontend;

std::string trim_text(std::string_view text) {
    std::size_t start = 0;
    while (start < text.size() &&
           std::isspace(static_cast<unsigned char>(text[start])) != 0) {
        ++start;
    }
    std::size_t end = text.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string(text.substr(start, end - start));
}

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

std::size_t round_up_to(std::size_t value, std::size_t align) {
    return align == 0 ? value : ((value + align - 1) / align) * align;
}

// Generous-but-finite caps: crafted annotations must reject, not crash
// or hang the compiler. Real programs sit orders of magnitude below.
constexpr std::size_t kMaxTypeSizeBytes = 16 * 1024 * 1024;
constexpr std::size_t kMaxTypeTextLength = 8192;
constexpr int kMaxTypeBracketDepth = 64;
constexpr std::size_t kMaxAggregateFields = 1024;
constexpr std::size_t kMaxChoiceCases = 1024;
constexpr std::size_t kMaxCasePayloads = 64;
constexpr int kMaxResolveDepth = 128;
constexpr long kMaxResolveExpansions = 200000;

bool is_power_of_two(std::size_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

struct ParsedType {
    bool is_ref = false;
    bool is_ref_mut = false;
    std::string base;
    std::vector<std::string> args; // normalized
};

// Splits generic arguments at top-level commas. Brackets and the
// parentheses of a nested `fn(A, B) -> R` nest; a ref prefix inside
// an argument contains no comma or bracket of its own.
std::optional<std::vector<std::string>> split_type_args(std::string_view text) {
    std::vector<std::string> args;
    int depth = 0;
    int paren_depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '[') {
            ++depth;
        } else if (c == ']') {
            if (--depth < 0) {
                return std::nullopt;
            }
        } else if (c == '(') {
            ++paren_depth;
        } else if (c == ')') {
            if (--paren_depth < 0) {
                return std::nullopt;
            }
        } else if (c == ',' && depth == 0 && paren_depth == 0) {
            args.push_back(trim_text(text.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (depth != 0 || paren_depth != 0) {
        return std::nullopt;
    }
    args.push_back(trim_text(text.substr(start)));
    for (const std::string& arg : args) {
        if (arg.empty()) {
            return std::nullopt;
        }
    }
    return args;
}

// Parses one type spelling. A scoped ref[s] prefix is the same borrow
// as ref (PRD Bagian 9: the scope name is a checker fact, not an ABI
// fact), so it parses as is_ref. Scoped ref mut[...] stays
// unparsed (base keeps the whole text) so resolution
// rejects them by name instead of silently accepting a borrowed form.
std::optional<ParsedType> parse_type(std::string_view type_text) {
    std::string trimmed = trim_text(type_text);
    if (trimmed.size() > kMaxTypeTextLength) {
        return std::nullopt;
    }
    int bracket_depth = 0;
    for (const char c : trimmed) {
        if (c == '[' && ++bracket_depth > kMaxTypeBracketDepth) {
            return std::nullopt;
        }
        if (c == ']') {
            --bracket_depth;
        }
    }
    ParsedType parsed;
    if (starts_with(trimmed, "ref[")) {
        const std::size_t close = trimmed.find(']');
        if (close == std::string::npos) {
            return std::nullopt;
        }
        parsed.is_ref = true;
        trimmed = trim_text(std::string_view(trimmed).substr(close + 1));
    } else if (starts_with(trimmed, "ref mut ")) {
        parsed.is_ref = true;
        parsed.is_ref_mut = true;
        trimmed = trim_text(std::string_view(trimmed).substr(8));
    } else if (starts_with(trimmed, "ref ")) {
        parsed.is_ref = true;
        trimmed = trim_text(std::string_view(trimmed).substr(4));
    }
    if (trimmed.empty()) {
        return std::nullopt;
    }
    if (starts_with(trimmed, "fn(")) {
        // A closure signature is one type spelling, parsed by
        // parse_direct_fn_type at resolution. Without this, a
        // signature whose parameter contains brackets but whose
        // return does not end in one (`fn(Vec[Int32]) -> Int32`,
        // `fn(Maybe[Int32]) -> Int32`) failed parse_type here
        // and never reached the Fn resolution branch, so an
        // owned container/choice parameter stayed staged by
        // accident while `fn(String) -> String` resolved.
        parsed.base = trimmed;
        return parsed;
    }
    const std::size_t bracket = trimmed.find('[');
    if (bracket == std::string::npos) {
        parsed.base = trimmed;
        return parsed;
    }
    if (trimmed.back() != ']') {
        return std::nullopt;
    }
    parsed.base = trim_text(std::string_view(trimmed).substr(0, bracket));
    const auto raw_args =
        split_type_args(std::string_view(trimmed).substr(bracket + 1, trimmed.size() - bracket - 2));
    if (!raw_args.has_value() || parsed.base.empty()) {
        return std::nullopt;
    }
    for (const std::string& arg : *raw_args) {
        parsed.args.push_back(normalize_direct_type(arg));
    }
    return parsed;
}

std::string join_args(const std::vector<std::string>& args) {
    std::string joined;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            joined += ", ";
        }
        joined += args[i];
    }
    return joined;
}

} // namespace

std::optional<DirectFnType> parse_direct_fn_type(std::string_view type_text) {
    const std::string trimmed = trim_text(type_text);
    if (!starts_with(trimmed, "fn(")) {
        return std::nullopt;
    }
    int depth = 0;
    std::size_t close = std::string::npos;
    for (std::size_t i = 2; i < trimmed.size(); ++i) {
        if (trimmed[i] == '(') {
            ++depth;
        } else if (trimmed[i] == ')' && --depth == 0) {
            close = i;
            break;
        }
    }
    if (close == std::string::npos) {
        return std::nullopt;
    }
    const std::string rest = trim_text(std::string_view(trimmed).substr(close + 1));
    if (!starts_with(rest, "->")) {
        return std::nullopt;
    }
    const std::string return_text = trim_text(std::string_view(rest).substr(2));
    if (return_text.empty()) {
        return std::nullopt;
    }
    DirectFnType parsed;
    const std::string params_text = trim_text(
        std::string_view(trimmed).substr(3, close - 3));
    if (!params_text.empty()) {
        const auto raw_params = split_type_args(params_text);
        if (!raw_params.has_value()) {
            return std::nullopt;
        }
        for (const std::string& param : *raw_params) {
            parsed.param_types.push_back(normalize_direct_type(param));
        }
    }
    parsed.return_type = normalize_direct_type(return_text);
    return parsed;
}

namespace {

// Substitutes type parameters in a declaration field/payload type,
// preserving a ref prefix exactly like the emitter's substituteTypeText.
std::string substitute_type(
    std::string_view type_text,
    const std::unordered_map<std::string, std::string>& bindings) {
    // A closure signature substitutes inside its parameters and
    // return (`fn(T) -> T` at T = Int32), preserving a ref prefix;
    // parse_type alone would treat the whole signature as one
    // unbound name and admission would reject the generic shape.
    {
        std::string normalized = normalize_direct_type(type_text);
        std::string prefix;
        std::string_view body = normalized;
        if (starts_with(body, "ref mut ")) {
            prefix = "ref mut ";
            body = body.substr(8);
        } else if (starts_with(body, "ref ")) {
            prefix = "ref ";
            body = body.substr(4);
        }
        if (starts_with(body, "fn(")) {
            if (const auto fn = parse_direct_fn_type(body); fn.has_value()) {
                std::vector<std::string> params;
                for (const std::string& param : fn->param_types) {
                    params.push_back(substitute_type(param, bindings));
                }
                return normalize_direct_type(
                    prefix + "fn(" + join_args(params) + ") -> " +
                    substitute_type(fn->return_type, bindings));
            }
            return normalized;
        }
    }
    const auto parsed = parse_type(normalize_direct_type(type_text));
    if (!parsed.has_value()) {
        return trim_text(type_text);
    }
    std::string prefix;
    if (parsed->is_ref_mut) {
        prefix = "ref mut ";
    } else if (parsed->is_ref) {
        prefix = "ref ";
    }
    if (parsed->args.empty()) {
        const auto found = bindings.find(parsed->base);
        return prefix + (found != bindings.end() ? found->second : parsed->base);
    }
    std::vector<std::string> substituted;
    substituted.reserve(parsed->args.size());
    for (const std::string& arg : parsed->args) {
        substituted.push_back(substitute_type(arg, bindings));
    }
    return normalize_direct_type(prefix + parsed->base + "[" + join_args(substituted) + "]");
}

bool valid_named_struct_symbol(const std::string& symbol) {
    return !symbol.empty() && symbol != "main" && !starts_with(symbol, "claw.runtime.") &&
        !starts_with(symbol, "llvm.") && symbol != "claw.slice" && symbol != "claw.buffer";
}

std::optional<DirectTypeInfo> resolve_type(
    const DirectProgram& program, const std::string& normalized,
    std::unordered_set<std::string>& active);

std::optional<DirectTypeInfo> resolve_aggregate_fields(
    const DirectProgram& program, DirectTypeInfo info,
    const std::vector<std::pair<std::string, std::string>>& field_types,
    std::unordered_set<std::string>& active) {
    if (field_types.size() > kMaxAggregateFields) {
        return std::nullopt;
    }
    std::size_t size = 0;
    std::size_t align = 1;
    for (const auto& [name, type] : field_types) {
        const auto field = resolve_type(program, type, active);
        // A closure value stored in a shape/tuple field admits
        // like any owned field: the fat pointer {code, env} is the
        // field slot, the aggregate drop releases the environment
        // exactly once through the Fn drop glue, and a borrow
        // capture cannot be stored (sema rejects it by name), so
        // the stored environment is owned or empty. The signature
        // subset is the Fn resolution: every signature type
        // that resolves natively, borrowed/nested included.
        if (!field.has_value() ||
            !is_power_of_two(field->align_bytes) ||
            field->align_bytes > 64 || field->size_bytes > kMaxTypeSizeBytes) {
            return std::nullopt;
        }
        const std::size_t offset = round_up_to(size, field->align_bytes);
        if (offset > kMaxTypeSizeBytes ||
            field->size_bytes > kMaxTypeSizeBytes - offset) {
            return std::nullopt;
        }
        info.fields.push_back(DirectFieldInfo{
            name, type, offset, field->size_bytes, field->align_bytes});
        size = offset + field->size_bytes;
        align = std::max(align, field->align_bytes);
        info.owned_drop = info.owned_drop || field->owned_drop;
    }
    info.align_bytes = align;
    info.size_bytes = round_up_to(size, align);
    if (info.size_bytes > kMaxTypeSizeBytes) {
        return std::nullopt;
    }
    return info;
}

std::optional<DirectTypeInfo> resolve_shape(
    const DirectProgram& program, const ParsedType& parsed, const std::string& normalized,
    std::unordered_set<std::string>& active) {
    const LirShape* found_shape = find_direct_shape(program, parsed.base);
    if (found_shape == nullptr) {
        return std::nullopt;
    }
    const LirShape& shape = *found_shape;
    // A view shape's single argument is its scope name, canonicalized to
    // "borrow" by normalize_direct_type; it carries no type parameters.
    // View shapes may store borrowed fields; normal shapes may not.
    if (shape.isViewShape) {
        if (!shape.typeParams.empty() || parsed.args.size() != 1 ||
            parsed.args.front() != "borrow") {
            return std::nullopt;
        }
    } else if (parsed.args.size() != shape.typeParams.size()) {
        return std::nullopt;
    }
    std::unordered_map<std::string, std::string> bindings;
    for (std::size_t i = 0; i < shape.typeParams.size(); ++i) {
        bindings[shape.typeParams[i]] = parsed.args[i];
    }
    std::vector<std::pair<std::string, std::string>> field_types;
    std::unordered_set<std::string> field_names;
    for (const LirShapeField& field : shape.fields) {
        if (!field_names.insert(field.name).second) {
            return std::nullopt; // duplicate field breaks init tracking
        }
        std::string field_type = normalize_direct_type(substitute_type(field.type, bindings));
        if (is_direct_ref_type(field_type) && !shape.isViewShape) {
            return std::nullopt;
        }
        // A zero-size field (Unit, an empty shape, a shape of
        // only zero-size fields) sits at the current offset with
        // size 0 and alignment 1, matching the frontend layout;
        // storing/loading it accesses 0 bytes.
        field_types.emplace_back(field.name, std::move(field_type));
    }
    DirectTypeInfo info;
    info.normalized = normalized;
    info.kind = DirectTypeKind::Shape;
    auto resolved = resolve_aggregate_fields(program, std::move(info), field_types, active);
    if (!resolved.has_value()) {
        return std::nullopt;
    }
    if (!shape.isViewShape &&
        direct_drop_method(program, normalized) != nullptr) {
        // A `Drop` shape has owned-drop glue however plain its
        // fields (a zero-size guard, an fd handle): the user
        // drop runs exactly once, before the fields.
        resolved->owned_drop = true;
    }
    if (shape.typeParams.empty()) {
        // The emitter names the struct by symbol and trusts the declared
        // layout; without one it cannot lower the shape at all.
        if (!shape.layout.has_value() || shape.layout->isTemplate ||
            !valid_named_struct_symbol(shape.linkage.symbol) ||
            shape.layout->fields.size() != resolved->fields.size()) {
            return std::nullopt;
        }
        resolved->named_struct = shape.linkage.symbol;
        for (std::size_t i = 0; i < resolved->fields.size(); ++i) {
            if (shape.layout->fields[i].name != resolved->fields[i].name) {
                return std::nullopt;
            }
        }
        if (!shape.isViewShape) {
            // The declared layout must equal the natural layout the
            // builder emits; anything else (align 0/3/huge, field
            // smaller than its type, overlapping offsets) is malformed
            // LIR and rejects here instead of producing invalid IR.
            if (shape.layout->sizeBytes != resolved->size_bytes ||
                shape.layout->alignBytes != resolved->align_bytes) {
                return std::nullopt;
            }
            for (std::size_t i = 0; i < resolved->fields.size(); ++i) {
                const LayoutFieldInfo& layout_field = shape.layout->fields[i];
                if (layout_field.offsetBytes != resolved->fields[i].offset_bytes ||
                    layout_field.sizeBytes != resolved->fields[i].size_bytes ||
                    layout_field.alignBytes != resolved->fields[i].align_bytes) {
                    return std::nullopt;
                }
            }
        } else if (!is_power_of_two(shape.layout->alignBytes) ||
                   shape.layout->alignBytes > 64 ||
                   shape.layout->sizeBytes > kMaxTypeSizeBytes) {
            return std::nullopt;
        }
        // View shapes keep the resolved field layout: the LIR layout
        // records an 8-byte slot for every ref[s] field, but the emitter
        // struct holds the inner type by value (slice, scalar, or the
        // borrowed shape itself), and that struct is the ABI truth.
    }
    return resolved;
}

std::optional<DirectTypeInfo> resolve_choice(
    const DirectProgram& program, const ParsedType& parsed, const std::string& normalized,
    std::unordered_set<std::string>& active) {
    const LirChoice* found_choice = find_direct_choice(program, parsed.base);
    if (found_choice == nullptr) {
        return std::nullopt;
    }
    const LirChoice& choice = *found_choice;
    if (parsed.args.size() != choice.typeParams.size() || !choice.layout.has_value()) {
        return std::nullopt;
    }
    std::unordered_map<std::string, std::string> bindings;
    for (std::size_t i = 0; i < choice.typeParams.size(); ++i) {
        bindings[choice.typeParams[i]] = parsed.args[i];
    }
    DirectTypeInfo info;
    info.normalized = normalized;
    info.kind = DirectTypeKind::Choice;
    info.tag_size_bytes = choice.layout->tagSizeBytes == 0 ? 4 : choice.layout->tagSizeBytes;
    if (info.tag_size_bytes != 4) {
        // Tag loads/stores and switch are i32 in the emitter.
        return std::nullopt;
    }

    if (choice.cases.size() > kMaxChoiceCases) {
        return std::nullopt;
    }
    std::size_t max_payload_size = 0;
    std::size_t max_payload_align = 1;
    std::unordered_set<std::string> case_names;
    for (std::size_t case_index = 0; case_index < choice.cases.size(); ++case_index) {
        const LirChoiceCase& item = choice.cases[case_index];
        if (!case_names.insert(item.name).second) {
            return std::nullopt;
        }
        DirectCaseInfo case_info;
        case_info.name = item.name;
        if (item.payloadTypes.size() > kMaxCasePayloads) {
            return std::nullopt;
        }
        std::size_t offset = 0;
        std::size_t variant_align = 1;
        for (std::size_t i = 0; i < item.payloadTypes.size(); ++i) {
            std::string payload_type =
                normalize_direct_type(substitute_type(item.payloadTypes[i], bindings));
            if (is_direct_ref_type(payload_type)) {
                // Borrow payload (Result[ref T, ArenaError] from
                // Arena.try_get): stored as the owner's address, one
                // pointer slot, no drop. ref Str never reaches here;
                // normalization folds it to the Str slice. The inner
                // type is validated unless it is the recursive type
                // currently being resolved.
                const std::string inner = strip_direct_ref(payload_type);
                if (!active.contains(inner)) {
                    const auto inner_info = resolve_type(program, inner, active);
                    // `ref fn(A) -> R` (Arena[fn(...)] try_get) is
                    // the same one-pointer borrow of the fat
                    // pointer; calling it borrows the environment.
                    if (!inner_info.has_value() ||
                        inner_info->kind == DirectTypeKind::Ref) {
                        return std::nullopt;
                    }
                }
                offset = round_up_to(offset, 8);
                if (offset > kMaxTypeSizeBytes - 8) {
                    return std::nullopt;
                }
                case_info.payload_fields.push_back(DirectFieldInfo{
                    "payload" + std::to_string(i), payload_type, offset, 8, 8});
                case_info.payload_types.push_back(std::move(payload_type));
                offset += 8;
                variant_align = std::max(variant_align, std::size_t{8});
                continue;
            }
            const auto payload = resolve_type(program, payload_type, active);
            // A closure payload (Maybe[fn(...)], Result[fn(...), E],
            // a user choice) admits like a shape field: the fat
            // pointer is the payload slot and the choice drop
            // releases the environment exactly once. The stored
            // value is owned -- a borrow-capture closure cannot be
            // stored (sema rejects the literal, admission's escape
            // proof rejects every other route).
            if (!payload.has_value()) {
                return std::nullopt;
            }
            if (!is_power_of_two(payload->align_bytes) ||
                payload->align_bytes > 64 ||
                payload->size_bytes > kMaxTypeSizeBytes) {
                return std::nullopt;
            }
            offset = round_up_to(offset, payload->align_bytes);
            if (offset > kMaxTypeSizeBytes ||
                payload->size_bytes > kMaxTypeSizeBytes - offset) {
                return std::nullopt;
            }
            case_info.payload_fields.push_back(DirectFieldInfo{
                "payload" + std::to_string(i), payload_type, offset,
                payload->size_bytes, payload->align_bytes});
            case_info.payload_types.push_back(std::move(payload_type));
            offset += payload->size_bytes;
            variant_align = std::max(variant_align, payload->align_bytes);
            info.owned_drop = info.owned_drop || payload->owned_drop;
        }
        max_payload_size =
            std::max(max_payload_size, round_up_to(offset, variant_align));
        max_payload_align = std::max(max_payload_align, variant_align);
        info.cases.push_back(std::move(case_info));
    }

    if (choice.typeParams.empty()) {
        if (choice.layout->isTemplate || !valid_named_struct_symbol(choice.linkage.symbol) ||
            choice.layout->variants.size() != info.cases.size()) {
            return std::nullopt;
        }
        // Declared layout must equal the natural layout (tag first,
        // payload at its alignment, total rounded to alignment);
        // payload_offset < tag_size or a payload smaller than its
        // type would store/drop out of bounds in generated code.
        const std::size_t expected_align =
            std::max(info.tag_size_bytes, max_payload_align);
        const std::size_t expected_payload_offset =
            round_up_to(info.tag_size_bytes, max_payload_align);
        const std::size_t expected_size = round_up_to(
            expected_payload_offset + max_payload_size, expected_align);
        if (choice.layout->payloadOffsetBytes != expected_payload_offset ||
            choice.layout->payloadSizeBytes != max_payload_size ||
            choice.layout->sizeBytes != expected_size ||
            choice.layout->alignBytes != expected_align ||
            expected_size > kMaxTypeSizeBytes) {
            return std::nullopt;
        }
        info.named_struct = choice.linkage.symbol;
        info.payload_offset_bytes = expected_payload_offset;
        info.payload_size_bytes = max_payload_size;
        info.size_bytes = expected_size;
        info.align_bytes = expected_align;
        for (std::size_t i = 0; i < info.cases.size(); ++i) {
            const LayoutVariantInfo& variant = choice.layout->variants[i];
            if (variant.payloadFields.size() != info.cases[i].payload_fields.size()) {
                return std::nullopt;
            }
            for (std::size_t j = 0; j < variant.payloadFields.size(); ++j) {
                const DirectFieldInfo& field = info.cases[i].payload_fields[j];
                if (variant.payloadFields[j].offsetBytes != field.offset_bytes ||
                    variant.payloadFields[j].sizeBytes != field.size_bytes ||
                    variant.payloadFields[j].alignBytes != field.align_bytes) {
                    return std::nullopt;
                }
            }
        }
        return info;
    }
    info.align_bytes = std::max(info.tag_size_bytes, max_payload_align);
    info.payload_offset_bytes = round_up_to(info.tag_size_bytes, max_payload_align);
    info.payload_size_bytes = max_payload_size;
    info.size_bytes =
        round_up_to(info.payload_offset_bytes + info.payload_size_bytes, info.align_bytes);
    return info;
}

// Fixed-array length literal: decimal digits only, non-zero, and the
// byte size must not overflow, mirroring fixedArrayLengthFromType.
std::optional<std::size_t> parse_array_length(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    std::size_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const unsigned digit = static_cast<unsigned>(c - '0');
        if (value > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
            return std::nullopt;
        }
        value = value * 10 + digit;
    }
    if (value == 0) {
        return std::nullopt;
    }
    return value;
}

std::optional<DirectTypeInfo> resolve_type(
    const DirectProgram& program, const std::string& normalized,
    std::unordered_set<std::string>& active);

// A borrowed element (`ref T`, `Maybe[ref T]`, a tuple of
// views) never stores in a collection. A `ref` inside a
// `fn(A) -> R` signature is not stored storage: the element
// is the owned fat pointer and the view is passed/returned
// at call time, exactly the frontend rule
// (typeContainsBorrowedStorage), so `Vec[fn() -> ref mut
// Pool[T, N]]` admits like any owned closure element.
bool contains_borrowed_ref_outside_fn(const std::string& type_text) {
    const std::string normalized = normalize_direct_type(type_text);
    if (starts_with(normalized, "fn(")) {
        return false;
    }
    const auto parsed = parse_type(normalized);
    if (!parsed.has_value()) {
        return normalized.find("ref ") != std::string::npos;
    }
    if (parsed->is_ref) {
        return true;
    }
    for (const std::string& arg : parsed->args) {
        if (contains_borrowed_ref_outside_fn(arg)) {
            return true;
        }
    }
    return false;
}

// Collection element boundary (PRD section 22 point 5), shared by
// Array[T, N], Vec[T], Span[T], Set[T], Queue[T] and Map[K, V]
// keys/values: the element type is unrestricted, including drop
// types and zero-size types (Unit, an empty shape, a shape of
// only zero-size fields; ratified design decision, 2026-12-25), and admits exactly
// when it resolves natively. A zero-size element takes the
// internal one-byte dummy slot stride from direct_slot_stride
// (admission.h), the same stride every container shares.
// Borrowed elements (ref T, Str, Span, a view shape, a ref
// payload) stay rejected: a collection owns (Vec, Array) or
// views (Span) stored elements, never a borrow. A recursive
// element currently being resolved (Node { kids: Vec[Node] }) is
// validated by the outer frame; the heap indirection's layout is
// known without resolving it again, and its drop glue is
// outlined in the builder.
std::optional<DirectTypeInfo> resolve_collection_element(
    const DirectProgram& program, const std::string& element_type,
    std::unordered_set<std::string>& active, bool allow_recursive) {
    if (contains_borrowed_ref_outside_fn(element_type)) {
        return std::nullopt;
    }
    if (allow_recursive && active.contains(element_type)) {
        DirectTypeInfo recursive;
        recursive.normalized = element_type;
        recursive.kind = DirectTypeKind::Shape;
        recursive.size_bytes = 8;
        recursive.align_bytes = 8;
        recursive.owned_drop = true;
        return recursive;
    }
    const auto element = resolve_type(program, element_type, active);
    // An owned `fn(A) -> R` element admits: the fat pointer is
    // the element slot and the collection drop glue drops each
    // environment exactly once, in reverse order. A borrow-
    // capture closure element cannot exist -- sema rejects
    // storing the literal and admission's escape proof rejects
    // binding/parameter routes by name.
    if (!element.has_value() ||
        element->kind == DirectTypeKind::Str ||
        element->kind == DirectTypeKind::Span ||
        element->kind == DirectTypeKind::Ref ||
        element->size_bytes % element->align_bytes != 0) {
        return std::nullopt;
    }
    if (element->kind == DirectTypeKind::Shape) {
        const auto element_parsed = parse_type(element_type);
        const LirShape* element_shape = element_parsed.has_value()
            ? find_direct_shape(program, element_parsed->base)
            : nullptr;
        if (element_shape != nullptr && element_shape->isViewShape) {
            return std::nullopt;
        }
    }
    return element;
}

std::optional<DirectTypeInfo> resolve_type(
    const DirectProgram& program, const std::string& normalized,
    std::unordered_set<std::string>& active) {
    // A type that contains itself by value (even through choice
    // payloads) has no finite layout; admission rejects it. The
    // cycles that resolve go through a heap indirection (Arena[T],
    // Anchor[T], Vec[T]) whose drop glue is outlined (see the
    // re-entry cases below).
    // Expansion budget: Pair[T]{a:T,b:T} nested to depth d otherwise
    // resolves in 2^d expansions per type_info call.
    thread_local int resolve_depth = 0;
    thread_local long resolve_expansions = 0;
    if (resolve_depth >= kMaxResolveDepth ||
        ++resolve_expansions > kMaxResolveExpansions) {
        return std::nullopt;
    }
    ++resolve_depth;
    const auto parsed = parse_type(normalized);
    if (!active.insert(normalized).second) {
        --resolve_depth;
        if (resolve_depth == 0) resolve_expansions = 0;
        // Re-entering the same Arena[T] is the recursive-payload
        // shape (Node { children: Arena[Node] }): the arena is a
        // heap indirection with outlined drop glue, so resolution
        // stops here; the outer frame validates the payload.
        if (parsed.has_value() && !parsed->is_ref && parsed->base == "Arena" &&
            parsed->args.size() == 1 && !is_direct_ref_type(parsed->args.front())) {
            DirectTypeInfo info;
            info.normalized = normalized;
            info.kind = DirectTypeKind::Arena;
            info.element_type = parsed->args.front();
            info.size_bytes = 8;
            info.align_bytes = 8;
            info.owned_drop = true;
            return info;
        }
        // The same cycle through a buffer container (Node { kids:
        // Vec[Node] }, Set[Node], Queue[Node], or Map[K, Node]
        // reached again through the recursive element/value):
        // the header layout ({ptr, len, cap} for Vec,
        // {ptr, len, cap, head} for Queue, {ptr, live, cap,
        // used, first_live} for Set/Map) is
        // known without resolving the element again; drop
        // recurses through the outlined buffer glue, reverse
        // live order, exactly once per element/pair.
        if (parsed.has_value() && !parsed->is_ref &&
            (((parsed->base == "Vec" || parsed->base == "Set" ||
               parsed->base == "Queue") &&
              parsed->args.size() == 1 &&
              !is_direct_ref_type(parsed->args.front())) ||
             (parsed->base == "Map" && parsed->args.size() == 2 &&
              !is_direct_ref_type(parsed->args[0]) &&
              !is_direct_ref_type(parsed->args[1])))) {
            DirectTypeInfo info;
            info.normalized = normalized;
            info.kind = parsed->base == "Vec" ? DirectTypeKind::Vec
                : parsed->base == "Set"       ? DirectTypeKind::Set
                : parsed->base == "Queue"     ? DirectTypeKind::Queue
                                              : DirectTypeKind::Map;
            if (info.kind == DirectTypeKind::Map) {
                info.key_type = parsed->args[0];
                info.value_type = parsed->args[1];
                info.element_type = "Tuple[" + parsed->args[0] + ", " +
                    parsed->args[1] + "]";
            } else {
                info.element_type = parsed->args.front();
            }
            info.size_bytes =
                (info.kind == DirectTypeKind::Set ||
                 info.kind == DirectTypeKind::Map)
                ? 40
                : info.kind == DirectTypeKind::Queue ? 32
                                                      : 24;
            info.align_bytes = 8;
            info.owned_drop = true;
            return info;
        }
        // The same cycle through a fixed array of heap indirections
        // (Tree { kids: Array[Arena[Tree], 1] } or Array[Vec[Tree],
        // 1]): each element is one pointer slot (Arena/Anchor) or
        // one buffer header (Vec), so the array layout is known
        // without resolving the payload again; drop recurses
        // through the outlined Arena/Anchor/Vec glue.
        if (parsed.has_value() && !parsed->is_ref && parsed->base == "Array" &&
            parsed->args.size() == 2) {
            const auto element_parsed = parse_type(parsed->args.front());
            const auto length = parse_array_length(parsed->args[1]);
            const std::size_t element_size =
                element_parsed.has_value() &&
                        (element_parsed->base == "Set" ||
                         element_parsed->base == "Map")
                    ? 40
                    : element_parsed.has_value() &&
                              element_parsed->base == "Queue"
                    ? 32
                    : element_parsed.has_value() &&
                              element_parsed->base == "Vec"
                    ? 24
                    : 8;
            if (element_parsed.has_value() && !element_parsed->is_ref &&
                (element_parsed->base == "Arena" ||
                 element_parsed->base == "Anchor" ||
                 element_parsed->base == "Vec" ||
                 element_parsed->base == "Set" ||
                 element_parsed->base == "Queue" ||
                 element_parsed->base == "Map") &&
                element_parsed->args.size() ==
                    (element_parsed->base == "Map" ? 2u : 1u) &&
                !is_direct_ref_type(element_parsed->args.front()) &&
                length.has_value() &&
                *length <= kMaxTypeSizeBytes / element_size) {
                DirectTypeInfo info;
                info.normalized = normalized;
                info.kind = DirectTypeKind::Array;
                info.element_type = parsed->args.front();
                info.array_length = *length;
                info.size_bytes = *length * element_size;
                info.align_bytes = 8;
                info.owned_drop = true;
                return info;
            }
        }
        return std::nullopt;
    }
    const auto finish = [&](std::optional<DirectTypeInfo> info) {
        active.erase(normalized);
        --resolve_depth;
        if (resolve_depth == 0) resolve_expansions = 0;
        return info;
    };
    DirectTypeInfo info;
    info.normalized = normalized;
    if (starts_with(normalized, "fn(")) {
        // Closure value (PRD section 22 point 10): fat pointer
        // {code, env}, owned drop releases a heap environment
        // exactly once (a borrow/non-capturing environment drops as
        // a no-op through its null drop header). A signature type
        // is admitted exactly when it resolves natively on its
        // own -- scalar, Str, Unit, owned, aggregate, borrowed
        // (`ref`/`ref mut`), Span, and nested `fn` parameters and
        // returns all pass through the same thunk ABI a named
        // function uses, so the frontend ownership rules for the
        // argument/result values are the whole contract. A type
        // that does not resolve (Float128, raw handles) stays
        // staged by name at the creation/call site.
        const auto fn = parse_direct_fn_type(normalized);
        if (!fn.has_value()) {
            return finish(std::nullopt);
        }
        const auto admitted_signature_type =
            [&](const std::string& type) {
                return resolve_type(program, type, active).has_value();
            };
        for (const std::string& param : fn->param_types) {
            if (!admitted_signature_type(param)) {
                return finish(std::nullopt);
            }
        }
        if (!admitted_signature_type(fn->return_type)) {
            return finish(std::nullopt);
        }
        info.kind = DirectTypeKind::Fn;
        info.size_bytes = 16;
        info.align_bytes = 8;
        info.owned_drop = true;
        info.fn_param_types = fn->param_types;
        info.fn_return_type = fn->return_type;
        return finish(info);
    }
    if (!parsed.has_value()) {
        return finish(std::nullopt);
    }
    if (parsed->is_ref) {
        const std::string inner = normalize_direct_type(
            normalized.substr(parsed->is_ref_mut ? 8 : 4));
        const auto inner_info = resolve_type(program, inner, active);
        // A borrowed closure (`ref fn(A) -> R`, reached through a
        // `ref Holder` field read or a ref parameter) materializes
        // as a copy of the fat pointer; calling it borrows the
        // environment and dropping the borrow is a no-op, so it
        // admits exactly when the signature does.
        if (!inner_info.has_value() ||
            inner_info->kind == DirectTypeKind::Ref) {
            return finish(std::nullopt);
        }
        info.kind = DirectTypeKind::Ref;
        info.element_type = inner;
        // A borrow materializes as the inner value itself (slice,
        // scalar, or aggregate copy), never as a pointer slot, except
        // for aggregate parameters which pass by address via passKind.
        info.size_bytes = inner_info->size_bytes;
        info.align_bytes = inner_info->align_bytes;
        info.owned_drop = false;
        return finish(info);
    }
    const std::string& base = parsed->base;
    const auto scalar = [&](DirectTypeKind kind, std::size_t size, std::size_t align) {
        info.kind = kind;
        info.size_bytes = size;
        info.align_bytes = align;
        return finish(info);
    };
    if (parsed->args.empty()) {
        if (base == "Unit") return scalar(DirectTypeKind::Unit, 0, 1);
        if (base == "Bool") return scalar(DirectTypeKind::Bool, 1, 1);
        if (base == "Int8" || base == "UInt8") return scalar(DirectTypeKind::Integer, 1, 1);
        if (base == "Int16" || base == "UInt16") return scalar(DirectTypeKind::Integer, 2, 2);
        if (base == "Char" || base == "Int32" || base == "UInt32") {
            return scalar(DirectTypeKind::Integer, 4, 4);
        }
        if (base == "Float32") return scalar(DirectTypeKind::Float, 4, 4);
        if (base == "Int64" || base == "UInt64" || base == "USize") {
            return scalar(DirectTypeKind::Integer, 8, 8);
        }
        if (base == "Float64") return scalar(DirectTypeKind::Float, 8, 8);
        if (base == "Int128" || base == "UInt128") {
            return scalar(DirectTypeKind::Integer, 16, 16);
        }
        if (base == "Str") return scalar(DirectTypeKind::Str, 16, 8);
        if (base == "CStr") {
            // Borrowed NUL-terminated pointer into Cat text
            // (as_c_str Ok payload / foreign parameter): one
            // word, no drop, never freed by Cat.
            info.element_type = "UInt8";
            return scalar(DirectTypeKind::Ref, 8, 8);
        }
        if (base == "Bytes" || base == "MutBytes") {
            // Confined borrowed byte buffer (as_bytes /
            // as_mut_bytes value / foreign parameter): the
            // slice pair {ptr, len}, no drop, never freed by
            // Cat. It expands to the two C arguments
            // (pointer, length) at the foreign call, so the
            // length is the owner's real length.
            info.kind = DirectTypeKind::Span;
            info.element_type = "UInt8";
            info.size_bytes = 16;
            info.align_bytes = 8;
            info.owned_drop = false;
            return finish(info);
        }
        if (base == "String") {
            info.owned_drop = true;
            return scalar(DirectTypeKind::String, 24, 8);
        }
        if (base == "CStrError" && find_direct_choice(program, base) == nullptr) {
            // Builtin failure choice of as_c_str when the
            // frontend emits no declaration for it: two
            // payload-less cases, tag only. A declared
            // CStrError resolves through resolve_choice.
            info.kind = DirectTypeKind::Choice;
            info.tag_size_bytes = 4;
            info.payload_offset_bytes = 4;
            info.payload_size_bytes = 0;
            info.size_bytes = 4;
            info.align_bytes = 4;
            for (const char* name : {"InteriorNul", "NotTerminated"}) {
                DirectCaseInfo item;
                item.name = name;
                info.cases.push_back(std::move(item));
            }
            return finish(info);
        }
        if (base == "ArenaError" && find_direct_choice(program, base) == nullptr) {
            // Builtin error choice when the frontend emits no
            // declaration for it: three payload-less cases, tag only.
            // A declared ArenaError resolves through resolve_choice.
            info.kind = DirectTypeKind::Choice;
            info.tag_size_bytes = 4;
            info.payload_offset_bytes = 4;
            info.payload_size_bytes = 0;
            info.size_bytes = 4;
            info.align_bytes = 4;
            for (const char* name : {"StaleId", "ForeignId", "OutOfBounds"}) {
                DirectCaseInfo item;
                item.name = name;
                info.cases.push_back(std::move(item));
            }
            return finish(info);
        }
    }
    if (base == "Arena" && parsed->args.size() == 1) {
        // Typed heap arena: opaque header pointer, owned drop drops
        // payloads in reverse order then frees storage. The payload
        // is validated unless it is the recursive type currently
        // being resolved (Node { inner: Arena[Node] } shapes). A
        // zero-size payload admits like every other container
        // (ratified design decision, 2026-12-25) at the direct_slot_stride dummy
        // stride the builder passes to the arena runtime.
        const std::string& payload_type = parsed->args.front();
        if (is_direct_ref_type(payload_type)) {
            return finish(std::nullopt);
        }
        if (!active.contains(payload_type)) {
            const auto payload = resolve_type(program, payload_type, active);
            // An owned `fn(A) -> R` payload admits like any owned
            // payload; the arena drop drops each environment once.
            if (!payload.has_value() ||
                payload->kind == DirectTypeKind::Ref ||
                payload->kind == DirectTypeKind::Str ||
                payload->kind == DirectTypeKind::Span) {
                return finish(std::nullopt);
            }
        }
        info.kind = DirectTypeKind::Arena;
        info.element_type = payload_type;
        info.size_bytes = 8;
        info.align_bytes = 8;
        info.owned_drop = true;
        return finish(info);
    }
    if (base == "Pool" && parsed->args.size() == 2) {
        // Inline fixed-capacity pool (Arena revision, PRD section
        // 22 point 14): header {tag, generation, len} then N payload
        // slots at payload stride, exactly the frontend layout
        // model (types_layout computePool), so a shape field's
        // declared layout matches. No heap: the slots live inside
        // the owner value. A payload cycle through Pool has no
        // finite layout and rejects here (sema names it first);
        // there is no re-entry case like Arena/Vec. The payload
        // boundary matches Arena[T]: owned and borrow-free, so
        // ref/Str/Span payloads stay rejected by name. A
        // zero-size payload takes the one-byte dummy slot stride
        // from direct_slot_stride, like every container.
        const std::string& payload_type = parsed->args.front();
        if (is_direct_ref_type(payload_type) || active.contains(payload_type)) {
            return finish(std::nullopt);
        }
        const auto payload = resolve_type(program, payload_type, active);
        if (!payload.has_value() ||
            payload->kind == DirectTypeKind::Ref ||
            payload->kind == DirectTypeKind::Str ||
            payload->kind == DirectTypeKind::Span ||
            !is_power_of_two(payload->align_bytes) ||
            payload->align_bytes > 64 ||
            payload->size_bytes % payload->align_bytes != 0) {
            return finish(std::nullopt);
        }
        const auto capacity = parse_array_length(parsed->args[1]);
        if (!capacity.has_value()) {
            return finish(std::nullopt);
        }
        info.kind = DirectTypeKind::Pool;
        info.element_type = payload_type;
        info.array_length = *capacity;
        info.align_bytes = std::max(std::size_t{8}, payload->align_bytes);
        const std::size_t header_bytes = round_up_to(24, info.align_bytes);
        if (*capacity >
            (kMaxTypeSizeBytes - header_bytes) / direct_slot_stride(*payload)) {
            return finish(std::nullopt);
        }
        info.size_bytes = round_up_to(
            header_bytes + *capacity * direct_slot_stride(*payload),
            info.align_bytes);
        if (info.size_bytes > kMaxTypeSizeBytes) {
            return finish(std::nullopt);
        }
        // Owned drop even for a plain payload, like Arena[T]: the
        // drop glue walks the live prefix in reverse order and is
        // a no-op when the payload carries no drop of its own.
        info.owned_drop = true;
        return finish(info);
    }
    if (base == "Id" && parsed->args.size() == 1) {
        // Plain handle {index, generation, tag}: freely copyable, no
        // drop, and the payload type is never resolved here so
        // self-referential payloads (Node { next: Maybe[Id[Node]] })
        // resolve without recursion. Id[fn(A) -> R] is the handle
        // Arena[fn(A) -> R].alloc returns.
        info.kind = DirectTypeKind::Id;
        info.element_type = parsed->args.front();
        info.size_bytes = 24;
        info.align_bytes = 8;
        info.owned_drop = false;
        return finish(info);
    }
    if (base == "Anchor" && parsed->args.size() == 1) {
        // A recursive payload currently being resolved (Node {
        // next: Anchor[Node] }) is validated by the outer frame,
        // exactly as for Arena[T]; the cell is one pointer slot
        // and its drop glue is outlined.
        if (!active.contains(parsed->args.front())) {
            const auto payload =
                resolve_type(program, parsed->args.front(), active);
            // An owned `fn(A) -> R` payload admits: the cell holds
            // the fat pointer and its drop releases the environment.
            if (!payload.has_value() || payload->kind == DirectTypeKind::Ref ||
                payload->size_bytes > kMaxTypeSizeBytes) {
                // Also keeps builder getInt64(size) from truncating.
                return finish(std::nullopt);
            }
        }
        info.kind = DirectTypeKind::Anchor;
        info.element_type = parsed->args.front();
        info.size_bytes = 8;
        info.align_bytes = 8;
        info.owned_drop = true;
        return finish(info);
    }
    if (base == "Tuple" && !parsed->args.empty()) {
        info.kind = DirectTypeKind::Tuple;
        std::vector<std::pair<std::string, std::string>> field_types;
        for (std::size_t i = 0; i < parsed->args.size(); ++i) {
            if (is_direct_ref_type(parsed->args[i])) {
                return finish(std::nullopt);
            }
            field_types.emplace_back(std::to_string(i), parsed->args[i]);
        }
        return finish(resolve_aggregate_fields(
            program, std::move(info), field_types, active));
    }
    if (base == "Range" && parsed->args.size() == 1 &&
        is_direct_integer_type(parsed->args.front())) {
        const auto element = resolve_type(program, parsed->args.front(), active);
        if (!element.has_value()) {
            return finish(std::nullopt);
        }
        info.kind = DirectTypeKind::Range;
        info.element_type = parsed->args.front();
        info.align_bytes = element->align_bytes;
        std::size_t size = round_up_to(0, element->align_bytes) + element->size_bytes;
        size = round_up_to(size, element->align_bytes) + element->size_bytes;
        size += 1; // Trailing inclusive flag, byte alignment in the emitter.
        info.size_bytes = round_up_to(size, info.align_bytes);
        return finish(info);
    }
    if (base == "Array" && parsed->args.size() == 2) {
        // PRD section 22 point 5: the element type is unrestricted,
        // including drop types (String, shape, choice/Maybe,
        // Anchor, Arena, Vec, nested Array). The array admits
        // exactly when its element resolves natively; owned_drop
        // follows the element and the builder drops elements in
        // reverse order. The stride is direct_slot_stride (the
        // one-byte dummy for a zero-size element), so every
        // element width lays out from one definition.
        const std::string& element_type = parsed->args.front();
        const auto element =
            resolve_collection_element(program, element_type, active, false);
        if (!element.has_value()) {
            return finish(std::nullopt);
        }
        const auto length = parse_array_length(parsed->args[1]);
        if (!length.has_value() ||
            *length > kMaxTypeSizeBytes / direct_slot_stride(*element)) {
            return finish(std::nullopt);
        }
        info.kind = DirectTypeKind::Array;
        info.element_type = element_type;
        info.array_length = *length;
        info.size_bytes = *length * direct_slot_stride(*element);
        info.align_bytes = element->align_bytes;
        info.owned_drop = element->owned_drop;
        return finish(info);
    }
    if (base == "Span" && parsed->args.size() == 1) {
        // Borrowed view {ptr, len} over the owner's elements; the
        // element boundary is the collection boundary above, owned
        // drop elements included. A Span never drops its elements:
        // the owner does, exactly once.
        const std::string& element_type = parsed->args.front();
        if (!resolve_collection_element(program, element_type, active, false)
                 .has_value()) {
            return finish(std::nullopt);
        }
        info.kind = DirectTypeKind::Span;
        info.element_type = element_type;
        info.size_bytes = 16;
        info.align_bytes = 8;
        return finish(info);
    }
    if (base == "Vec" && parsed->args.size() == 1) {
        // Owned heap buffer {ptr, len, cap}, the String layout;
        // the element boundary is the collection boundary above,
        // owned drop elements included. The builder drops the
        // remaining elements in reverse order through outlined
        // glue, then frees the buffer exactly once.
        const std::string& element_type = parsed->args.front();
        if (!resolve_collection_element(program, element_type, active, true)
                 .has_value()) {
            return finish(std::nullopt);
        }
        info.kind = DirectTypeKind::Vec;
        info.element_type = element_type;
        info.size_bytes = 24;
        info.align_bytes = 8;
        info.owned_drop = true;
        return finish(info);
    }
    if ((base == "Set" || base == "Queue") && parsed->args.size() == 1) {
        // Set[T]: owned hashed header {ptr, live, cap, used,
        // first_live} over dense berlubang slots (i48).
        // Queue[T]: owned heap buffer {ptr, len, cap, head}
        // (i50 head offset; live elements are
        // [head, head + len)). Elements take the collection
        // element boundary
        // above, owned drop elements included. Whether T may be
        // a Set element at all (Hash and Equal) is checked at
        // the Set operations, exactly as Show is checked at its
        // use: the storage layout and drop are defined for every
        // resolved element. The builder drops remaining live
        // elements in reverse order through the outlined buffer
        // glue (Set holes skipped), then frees the buffer
        // exactly once.
        const std::string& element_type = parsed->args.front();
        if (!resolve_collection_element(program, element_type, active, true)
                 .has_value()) {
            return finish(std::nullopt);
        }
        info.kind = base == "Set" ? DirectTypeKind::Set
                                  : DirectTypeKind::Queue;
        info.element_type = element_type;
        info.size_bytes = base == "Set" ? 40 : 32;
        info.align_bytes = 8;
        info.owned_drop = true;
        return finish(info);
    }
    if (base == "Map" && parsed->args.size() == 2) {
        // Owned hashed header {ptr, live, cap, used,
        // first_live} over dense berlubang Tuple[K, V] pairs in
        // insertion order (i48). Key and value each take the
        // collection element boundary above (owned, borrow-free;
        // a Str key/value cannot be stored), and the pair takes
        // the ordinary tuple layout, so pair drop is the tuple
        // drop (key then value) and the buffer drop is the Vec
        // glue over the pair type. Whether K may be a Map key
        // (Hash and Equal) is checked at the Map operations.
        const std::string& key_type = parsed->args[0];
        const std::string& value_type = parsed->args[1];
        const auto key =
            resolve_collection_element(program, key_type, active, true);
        const auto value =
            resolve_collection_element(program, value_type, active, true);
        if (!key.has_value() || !value.has_value()) {
            return finish(std::nullopt);
        }
        info.kind = DirectTypeKind::Map;
        info.key_type = key_type;
        info.value_type = value_type;
        info.element_type = "Tuple[" + key_type + ", " + value_type + "]";
        // Pair fields mirror the tuple layout. A recursive key/
        // value currently being resolved (Node { m: Map[String,
        // Node] }) carries the collection placeholder size
        // here; the header layout never depends on it and the
        // builder re-resolves the pair type itself, where the
        // cycle passes through this Map and the true tuple
        // layout is computed.
        std::size_t offset = 0;
        std::size_t pair_align = 1;
        const std::pair<std::string, DirectTypeInfo> pair_fields[2] = {
            {key_type, *key}, {value_type, *value}};
        for (std::size_t i = 0; i < 2; ++i) {
            offset = round_up_to(offset, pair_fields[i].second.align_bytes);
            info.fields.push_back(DirectFieldInfo{
                std::to_string(i), pair_fields[i].first, offset,
                pair_fields[i].second.size_bytes,
                pair_fields[i].second.align_bytes});
            offset += pair_fields[i].second.size_bytes;
            pair_align = std::max(pair_align, pair_fields[i].second.align_bytes);
        }
        info.size_bytes = 40;
        info.align_bytes = 8;
        info.owned_drop = true;
        return finish(info);
    }
    if (find_direct_shape(program, base) != nullptr) {
        return finish(resolve_shape(program, *parsed, normalized, active));
    }
    if (find_direct_choice(program, base) != nullptr) {
        return finish(resolve_choice(program, *parsed, normalized, active));
    }
    return finish(std::nullopt);
}

} // namespace

bool is_scope_name(std::string_view text) {
    // Scope names are lowercase identifiers; type parameters must start
    // with an uppercase letter (sema), so a lone lowercase argument is
    // a scope argument, never a type argument.
    if (text.empty() || (text.front() < 'a' || text.front() > 'z') &&
        text.front() != '_') {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

std::string normalize_direct_type(std::string_view type_text) {
    const std::string trimmed = trim_text(type_text);
    if (trimmed.size() > kMaxTypeTextLength) {
        return trimmed; // resolution rejects by name; no deep recursion
    }
    int bracket_depth = 0;
    for (const char c : trimmed) {
        if (c == '[' && ++bracket_depth > kMaxTypeBracketDepth) {
            return trimmed;
        }
        if (c == ']') {
            --bracket_depth;
        }
    }
    if (starts_with(trimmed, "ref mut[")) {
        // Rejected by the parser (PRD Bagian 9); keep the spelling so
        // admission rejects it by name instead of folding it to ref mut.
        return trimmed;
    }
    if (starts_with(trimmed, "ref[")) {
        const std::size_t close = trimmed.find(']');
        if (close != std::string::npos) {
            return normalize_direct_type(
                "ref " + trim_text(std::string_view(trimmed).substr(close + 1)));
        }
        return trimmed;
    }
    if (trimmed == "ref Str") {
        return "Str";
    }
    {
        // Canonical closure spelling `fn(A, B) -> R`, with an
        // optional ref prefix kept explicit so admission rejects
        // `ref fn(...)` by name instead of folding it away.
        std::string prefix;
        std::string_view body = trimmed;
        if (starts_with(body, "ref mut ")) {
            prefix = "ref mut ";
            body = body.substr(8);
        } else if (starts_with(body, "ref ")) {
            prefix = "ref ";
            body = body.substr(4);
        }
        if (starts_with(body, "fn(")) {
            if (const auto fn = parse_direct_fn_type(body); fn.has_value()) {
                std::string joined;
                for (std::size_t i = 0; i < fn->param_types.size(); ++i) {
                    if (i > 0) {
                        joined += ", ";
                    }
                    joined += fn->param_types[i];
                }
                return prefix + "fn(" + joined + ") -> " + fn->return_type;
            }
            return trimmed;
        }
    }
    const auto parsed = parse_type(trimmed);
    if (!parsed.has_value()) {
        return trimmed;
    }
    std::string prefix;
    if (parsed->is_ref_mut) {
        prefix = "ref mut ";
    } else if (parsed->is_ref) {
        prefix = "ref ";
    }
    if (parsed->args.empty()) {
        return prefix + parsed->base;
    }
    std::vector<std::string> args = parsed->args;
    if (args.size() == 1 && is_scope_name(args.front())) {
        // View-shape scope argument: every scope name is the same ABI,
        // canonicalized to the formal spelling used in signatures.
        args.front() = "borrow";
    }
    return prefix + parsed->base + "[" + join_args(args) + "]";
}

bool is_direct_ref_type(std::string_view normalized_type) {
    return starts_with(normalized_type, "ref ") || starts_with(normalized_type, "ref mut ");
}

std::string strip_direct_ref(std::string_view normalized_type) {
    if (starts_with(normalized_type, "ref mut ")) {
        return std::string(normalized_type.substr(8));
    }
    if (starts_with(normalized_type, "ref ")) {
        return std::string(normalized_type.substr(4));
    }
    return std::string(normalized_type);
}

bool direct_types_compatible(std::string_view declared, std::string_view expected) {
    const std::string declared_normalized = normalize_direct_type(declared);
    const std::string expected_normalized = normalize_direct_type(expected);
    if (declared_normalized == expected_normalized ||
        strip_direct_ref(declared_normalized) == strip_direct_ref(expected_normalized)) {
        return true;
    }
    // A closure returning an exclusive view stands where the
    // shared-view signature is expected (the frontend
    // downgrade): parameters stay invariant, only the return
    // weakens `ref mut` to `ref`, never the reverse.
    const auto declared_fn = parse_direct_fn_type(declared_normalized);
    const auto expected_fn = parse_direct_fn_type(expected_normalized);
    if (!declared_fn.has_value() || !expected_fn.has_value() ||
        declared_fn->param_types != expected_fn->param_types) {
        return false;
    }
    if (starts_with(declared_fn->return_type, "ref mut ") &&
        starts_with(expected_fn->return_type, "ref ") &&
        !starts_with(expected_fn->return_type, "ref mut ")) {
        return strip_direct_ref(declared_fn->return_type) ==
            strip_direct_ref(expected_fn->return_type);
    }
    return direct_types_compatible(
        declared_fn->return_type, expected_fn->return_type);
}

std::optional<DirectTypeInfo> resolve_direct_type(
    const DirectProgram& program, std::string_view type_text) {
    std::unordered_set<std::string> active;
    return resolve_type(program, normalize_direct_type(type_text), active);
}

bool is_admitted_direct_type(const DirectProgram& program, std::string_view type_text) {
    return resolve_direct_type(program, type_text).has_value();
}

bool is_direct_ref_mut_scalar_type(
    const DirectProgram& program, std::string_view type_text) {
    const std::string normalized = normalize_direct_type(type_text);
    if (!starts_with(normalized, "ref mut ")) {
        return false;
    }
    const auto inner = resolve_direct_type(program, strip_direct_ref(normalized));
    return inner.has_value() &&
        (inner->kind == DirectTypeKind::Bool ||
         inner->kind == DirectTypeKind::Integer ||
         inner->kind == DirectTypeKind::Float);
}

bool direct_ref_inline_is_address(
    const DirectProgram& program, std::string_view type_text) {
    const std::string normalized = normalize_direct_type(type_text);
    if (!is_direct_ref_type(normalized)) {
        return false;
    }
    // A `ref mut` return carries the owner's address,
    // never a copy detached from the owner: a closure
    // returning its `ref mut Vec[...]` parameter must
    // hand back the caller's slot so a push through the
    // result grows the caller's vector (the pointee copy
    // this replaced silently lost that mutation). A
    // shared `ref` return does the same exactly when
    // the pointee kind already travels by address as a
    // parameter (direct_param_is_address: containers,
    // inline Array/Pool storage, shapes, choices), so
    // the returned address names the real owner slot.
    // Every other shared view (scalar, String, Span,
    // Str, closure, tuple) keeps the pointee-copy ABI:
    // its parameter arrives by value, so an address
    // return would name the callee's parameter copy.
    const auto inner =
        resolve_direct_type(program, strip_direct_ref(normalized));
    if (!inner.has_value()) {
        return false;
    }
    if ((normalized.rfind("ref mut ", 0) == 0 ||
         normalized.find("] mut ") != std::string::npos) &&
        inner->kind != DirectTypeKind::Span &&
        inner->kind != DirectTypeKind::Str) {
        // Span/Str pointees keep the slice-copy ABI: the
        // parameter arrives as a fat pointer by value and
        // element stores reach the owner through it.
        return true;
    }
    switch (inner->kind) {
    case DirectTypeKind::Vec:
    case DirectTypeKind::Set:
    case DirectTypeKind::Map:
    case DirectTypeKind::Queue:
    case DirectTypeKind::Array:
    case DirectTypeKind::Pool:
    case DirectTypeKind::Shape:
    case DirectTypeKind::Choice:
        return true;
    default:
        return false;
    }
}

frontend::AbiPassKind direct_type_pass_kind(
    const DirectProgram& program, std::string_view type_text) {
    const std::string normalized = normalize_direct_type(type_text);
    const auto resolved = resolve_direct_type(program, normalized);
    if (!resolved.has_value()) {
        return frontend::AbiPassKind::Unknown;
    }
    if (resolved->kind == DirectTypeKind::Ref) {
        return frontend::AbiPassKind::Borrow;
    }
    if (resolved->kind == DirectTypeKind::Unit) {
        return frontend::AbiPassKind::Void;
    }
    if (resolved->kind == DirectTypeKind::Bool ||
        resolved->kind == DirectTypeKind::Integer ||
        resolved->kind == DirectTypeKind::Float) {
        return frontend::AbiPassKind::Scalar;
    }
    // Arena/Anchor are opaque heap handles: one pointer word,
    // always direct, like the frontend Pointer/OpaqueHandle kinds.
    if (resolved->kind == DirectTypeKind::Arena ||
        resolved->kind == DirectTypeKind::Anchor) {
        return frontend::AbiPassKind::Direct;
    }
    return resolved->size_bytes <= 16 && resolved->align_bytes <= 8
        ? frontend::AbiPassKind::Direct
        : frontend::AbiPassKind::Indirect;
}

bool direct_param_is_address(
    const DirectProgram& program, const frontend::LirParam& param) {
    if (param.passKind == frontend::AbiPassKind::Indirect) {
        return true;
    }
    if (param.passKind != frontend::AbiPassKind::Borrow) {
        return false;
    }
    if (is_direct_ref_mut_scalar_type(program, param.type)) {
        return true;
    }
    const std::string stripped = strip_direct_ref(normalize_direct_type(param.type));
    const std::size_t bracket = stripped.find('[');
    const std::string base = bracket == std::string::npos
        ? stripped
        : stripped.substr(0, bracket);
    // A borrowed Vec/Set/Map/Queue carries the owner's
    // buffer-header address, not a by-value copy: push/insert/
    // remove/pop write ptr/len/cap back into the owner slot, and
    // a copy would lose the growth (and a Map.get ref must name
    // the owner's pair, not a snapshot's). A borrowed
    // Pool/Array likewise carries the owner's inline-storage
    // address: alloc/reset/index stores/replace/span must reach
    // the caller's storage, and an owned-element Array copy would
    // drop the same elements twice.
    if (base == "Vec" || base == "Set" || base == "Map" ||
        base == "Queue" || base == "Pool" || base == "Array" ||
        find_direct_shape(program, base) != nullptr ||
        find_direct_choice(program, base) != nullptr) {
        return true;
    }
    // Every other `ref mut` borrow carries the owner's
    // address, not a by-value copy: assignment to a mutated
    // closure capture (the one writer of a `ref mut` outlined
    // parameter) and to a named `ref mut` parameter ident
    // drops the old pointee and stores the new value into
    // the owner's slot, and that store must persist for
    // every pointee kind -- an owned value (String, Anchor,
    // Arena, a closure value) would drop the same allocation
    // twice from a copy, and a plain aggregate or handle
    // (Tuple, Range, Id) would silently lose the assignment
    // (the store-through admission check rejected those
    // captures outright while the copy ABI stood).
    // The two view fat pointers are the exception: a
    // `ref mut Span[T]` / `ref mut Str` parameter keeps the
    // direct slice aggregate ABI (SysV x64 two-register
    // form, pinned by the operator-index-compound harness).
    // Element stores reach the owner's elements through the
    // slice pointer itself, and reseating the view binding
    // is not a reachable assignment -- sema rejects
    // `values = other_span` for a `ref mut Span` parameter
    // (type mismatch) and a mutated Span/Str capture
    // assignment in the frontend -- so no store needs the
    // owner's slot address for a view pointee.
    if (normalize_direct_type(param.type).rfind("ref mut ", 0) == 0 &&
        base != "Span" && base != "Str") {
        return true;
    }
    return false;
}

} // namespace claw::codegen::direct
