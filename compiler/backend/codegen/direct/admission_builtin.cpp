#include "backend/codegen/direct/admission_internal.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

// Builtins admitted direct are exactly the families proven native on
// the text path: ownership constructors/accessors, Str byte access,
// sized len/is_empty (Str/String/Span/Vec), String/Vec capacity,
// Vec.literal/Vec.span for plain Int32/UInt8 elements, Str search,
// and the experimental Arena heap profile (new/alloc/reset, plain
// payloads only). Registered-but-unlowered methods (find_byte,
// has_capacity, Span.slice, collection mutation, ...) stay rejected.
// Arena payloads must be plain: no owned drop anywhere inside, and no
// borrowed/handle storage. Sema enforces this for source programs;
// admission re-verifies it so malformed LIR cannot smuggle a leak.
bool is_plain_arena_payload(const DirectProgram& program, const DirectTypeInfo& info,
                            std::unordered_set<std::string>& active) {
    if (info.owned_drop) {
        return false;
    }
    switch (info.kind) {
    case DirectTypeKind::Bool:
    case DirectTypeKind::Integer:
    case DirectTypeKind::Float:
        return true;
    case DirectTypeKind::Array: {
        const auto element = resolve_direct_type(program, info.element_type);
        return element.has_value() && is_plain_arena_payload(program, *element, active);
    }
    case DirectTypeKind::Tuple:
    case DirectTypeKind::Shape: {
        if (!active.insert(info.normalized).second) {
            return true;
        }
        bool plain = true;
        for (const DirectFieldInfo& field : info.fields) {
            const auto field_info = resolve_direct_type(program, field.type);
            if (!field_info.has_value() ||
                !is_plain_arena_payload(program, *field_info, active)) {
                plain = false;
                break;
            }
        }
        active.erase(info.normalized);
        return plain;
    }
    case DirectTypeKind::Choice: {
        if (!active.insert(info.normalized).second) {
            return true;
        }
        bool plain = true;
        for (const DirectCaseInfo& item : info.cases) {
            for (const std::string& payload : item.payload_types) {
                const auto payload_info = resolve_direct_type(program, payload);
                if (!payload_info.has_value() ||
                    !is_plain_arena_payload(program, *payload_info, active)) {
                    plain = false;
                    break;
                }
            }
            if (!plain) {
                break;
            }
        }
        active.erase(info.normalized);
        return plain;
    }
    default:
        return false;
    }
}

void validate_builtin_call(FunctionContext& context, const LirCallInst& call) {
    const std::string tag = call.builtinTag.value_or(tail_segment(call.callee));
    const std::string method = tail_segment(tag);
    const auto require_result_type = [&](std::string_view expected) {
        if (!direct_types_compatible(call.type, expected)) {
            reject_admission(context.where() + ": builtin '" + tag + "' declares type '" +
                call.type + "' but '" + std::string(expected) + "' is required.");
        }
        require_admitted_type(context, call.type, "builtin result");
    };
    if (tag == "Char.from") {
        if (call.builtinReceiver.has_value() || call.args.size() != 1) {
            reject_admission(context.where() +
                ": builtin 'Char.from' must take exactly one UInt32 argument.");
        }
        validate_value(context, call.args.front(), "UInt32", "Char.from argument");
        require_result_type("Maybe[Char]");
        return;
    }
    if (tag == "Vec.literal") {
        if (call.builtinReceiver.has_value()) {
            reject_admission(context.where() +
                ": builtin 'Vec.literal' must not have a receiver value.");
        }
        const DirectTypeInfo result = require_admitted_type(context, call.type, "builtin result");
        if (result.kind != DirectTypeKind::Vec) {
            reject_admission(context.where() + ": builtin 'Vec.literal' result type '" +
                call.type + "' is not Vec[Int32] or Vec[UInt8].");
        }
        for (const LirValue& arg : call.args) {
            validate_value(context, arg, result.element_type, "Vec.literal element");
        }
        return;
    }
    if (tag == "String.from") {
        if (call.builtinReceiver.has_value() || call.args.size() != 1) {
            reject_admission(context.where() +
                ": builtin 'String.from' must take exactly one Str argument.");
        }
        validate_value(context, call.args.front(), "Str", "String.from argument");
        require_result_type("String");
        return;
    }
    if (tag == "Anchor.new") {
        if (call.builtinReceiver.has_value() || call.args.size() != 1) {
            reject_admission(context.where() +
                ": builtin 'Anchor.new' must take exactly one argument.");
        }
        const DirectTypeInfo result = require_admitted_type(context, call.type, "builtin result");
        if (result.kind != DirectTypeKind::Anchor) {
            reject_admission(context.where() + ": builtin 'Anchor.new' result type '" +
                call.type + "' is not Anchor[T].");
        }
        validate_value(context, call.args.front(), result.element_type, "Anchor.new argument");
        return;
    }
if (tag == "Arena.new") {
        if (call.builtinReceiver.has_value() || !call.args.empty()) {
            reject_admission(context.where() +
                ": builtin 'Arena.new' must take exactly zero arguments.");
        }
        require_result_type("Arena");
        return;
    }
    if (tag == "Arena.alloc" || tag == "Arena.reset") {
        if (!call.builtinReceiver.has_value()) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' has no explicit receiver value.");
        }
        const LirValue& arena_receiver = *call.builtinReceiver;
        const DirectTypeInfo arena_receiver_type =
            require_admitted_type(context, arena_receiver.type, "builtin receiver");
        if (strip_direct_ref(arena_receiver_type.normalized) != "Arena") {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                arena_receiver.type + "' is not Arena.");
        }
        validate_value(context, arena_receiver, arena_receiver.type, "builtin receiver");
        if (tag == "Arena.reset") {
            if (!call.args.empty()) {
                reject_admission(context.where() +
                    ": builtin 'Arena.reset' takes no arguments, got " +
                    std::to_string(call.args.size()) + ".");
            }
            require_result_type("Unit");
            return;
        }
        if (call.args.size() != 1) {
            reject_admission(context.where() +
                ": builtin 'Arena.alloc' takes 1 argument, got " +
                std::to_string(call.args.size()) + ".");
        }
        const DirectTypeInfo payload = require_admitted_type(
            context, call.args.front().type, "Arena.alloc payload");
        std::unordered_set<std::string> active;
        if (!is_plain_arena_payload(context.program, payload, active)) {
            reject_admission(context.where() + ": builtin 'Arena.alloc' payload type '" +
                call.args.front().type +
                "' is not a plain payload (owned or borrowed values are not supported here yet).");
        }
        validate_value(context, call.args.front(), payload.normalized, "Arena.alloc argument");
        require_result_type("ref " + payload.normalized);
        return;
    }
    const bool is_byte_method = method == "byte_at" || method == "first_byte" ||
        method == "last_byte";
    const bool is_sized_method = method == "len" || method == "is_empty";
    const bool is_search_method = method == "starts_with" || method == "ends_with" ||
        method == "contains";
    const bool is_known_receiver_method = tag == "Anchor.get" || tag == "String.as_str" ||
        tag == "String.clone" || tag == "Array.span" || tag == "Vec.span" ||
        is_byte_method || is_sized_method ||
        is_search_method || method == "capacity";
    if (!is_known_receiver_method) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' is not supported by the native backend yet (only Char.from, String.from, String.as_str, "
            "String.clone, String.len, String.is_empty, String.capacity, "
            "Vec.literal, Vec.len, Vec.is_empty, Vec.capacity, Vec.span, "
            "Arena.new, Arena.alloc, Arena.reset, "
            "Anchor.new, Anchor.get, Str.len, Str.is_empty, Str.starts_with, "
            "Str.ends_with, Str.contains, Str.byte_at, Str.first_byte, "
            "Str.last_byte, Span.len, Span.is_empty and Array.span).");
    }
    if (!call.builtinReceiver.has_value()) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' has no explicit receiver value.");
    }
    const std::size_t expected_args =
        (method == "byte_at" || is_search_method) ? 1 : 0;
    if (call.args.size() != expected_args) {
        reject_admission(context.where() + ": builtin '" + tag + "' takes " +
            std::to_string(expected_args) + (expected_args == 1 ? " argument, got " : " arguments, got ") +
            std::to_string(call.args.size()) + ".");
    }
    const LirValue& receiver = *call.builtinReceiver;
    const DirectTypeInfo receiver_type =
        require_admitted_type(context, receiver.type, "builtin receiver");
    const std::string receiver_stripped = strip_direct_ref(receiver_type.normalized);
    const std::string receiver_base = type_base_name(receiver_stripped);
    // A qualified tag must name the actual receiver family; a bare
    // method tag is resolved from the receiver type alone.
    const std::size_t dot = tag.rfind('.');
    if (dot != std::string::npos && tag.substr(0, dot) != receiver_base) {
        reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
            receiver.type + "' does not match the builtin receiver family.");
    }
    if (tag == "Anchor.get") {
        const auto anchor = resolve_direct_type(context.program, receiver_stripped);
        if (!anchor.has_value() || anchor->kind != DirectTypeKind::Anchor) {
            reject_admission(context.where() + ": builtin 'Anchor.get' receiver type '" +
                receiver.type + "' is not Anchor[T].");
        }
        validate_value(context, receiver, receiver.type, "Anchor.get receiver");
        require_result_type("ref " + anchor->element_type);
        return;
    }
    if (tag == "Array.span") {
        // Span construction from a borrowed fixed array (maturity
        // K6): the span points at the owner's elements with the
        // array's static length.
        const auto array = resolve_direct_type(context.program, receiver_stripped);
        if (!array.has_value() || array->kind != DirectTypeKind::Array) {
            reject_admission(context.where() + ": builtin 'Array.span' receiver type '" +
                receiver.type + "' is not Array[Int32/UInt8, N].");
        }
        validate_value(context, receiver, receiver.type, "Array.span receiver");
        require_result_type("Span[" + array->element_type + "]");
        return;
    }
    if (tag == "Vec.span") {
        const auto vec = resolve_direct_type(context.program, receiver_stripped);
        if (!vec.has_value() || vec->kind != DirectTypeKind::Vec) {
            reject_admission(context.where() + ": builtin 'Vec.span' receiver type '" +
                receiver.type + "' is not Vec[Int32] or Vec[UInt8].");
        }
        validate_value(context, receiver, receiver.type, "Vec.span receiver");
        require_result_type("Span[" + vec->element_type + "]");
        return;
    }
    if (is_byte_method || is_search_method) {
        if (receiver_base != "Str") {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not Str.");
        }
        validate_value(context, receiver, receiver.type, "builtin receiver");
        if (is_byte_method) {
            if (expected_args == 1) {
                validate_value(context, call.args.front(), "USize", "byte_at index");
            }
            require_result_type("UInt8");
        } else {
            validate_value(context, call.args.front(), "ref Str", "Str search argument");
            require_result_type("Bool");
        }
        return;
    }
    if (is_sized_method) {
        if (receiver_base != "Str" && receiver_base != "String" &&
            receiver_base != "Span" && receiver_base != "Vec") {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not Str, String, Span or Vec.");
        }
        validate_value(context, receiver, receiver.type, "builtin receiver");
        require_result_type(method == "len" ? "USize" : "Bool");
        return;
    }
    if (method == "capacity") {
        if (receiver_base != "String" && receiver_base != "Vec") {
            reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
                receiver.type + "' is not String or Vec.");
        }
        validate_value(context, receiver, receiver.type, "builtin receiver");
        require_result_type("USize");
        return;
    }
    if (receiver_base != "String") {
        reject_admission(context.where() + ": builtin '" + tag + "' receiver type '" +
            receiver.type + "' is not String.");
    }
    validate_value(context, receiver, receiver.type, "builtin receiver");
    require_result_type(tag == "String.as_str" ? "ref Str" : "String");
}

} // namespace admission_detail

} // namespace claw::codegen::direct
