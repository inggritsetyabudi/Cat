#include "backend/codegen/direct/admission_internal.h"

#include <cctype>
#include <optional>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

bool is_terminator_inst(const LirInst& inst) {
    if (const auto* try_inst = std::get_if<LirTryInst>(&inst)) {
        // Without a success label the ok binding materializes inline and
        // the block continues; with one, try branches like the emitter.
        return !try_inst->successLabel.empty();
    }
    return std::holds_alternative<LirReturnInst>(inst) ||
        std::holds_alternative<LirBranchInst>(inst) ||
        std::holds_alternative<LirGotoInst>(inst) ||
        std::holds_alternative<LirBreakInst>(inst) ||
        std::holds_alternative<LirContinueInst>(inst) ||
        std::holds_alternative<LirSwitchInst>(inst) ||
        std::holds_alternative<LirIterNextInst>(inst) ||
        std::holds_alternative<LirDefectInst>(inst);
}

const char* inst_kind_name(const LirInst& inst) {
    return std::visit(
        [](const auto& value) -> const char* {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, LirObjectInst>) return "object";
            if constexpr (std::is_same_v<T, LirPhiInst>) return "phi";
            if constexpr (std::is_same_v<T, LirBoundsCheckInst>) return "bounds check";
            if constexpr (std::is_same_v<T, LirStoreInst>) return "store";
            if constexpr (std::is_same_v<T, LirStoreFieldInst>) return "field store";
            if constexpr (std::is_same_v<T, LirReturnInst>) return "return";
            if constexpr (std::is_same_v<T, LirDiscardInst>) return "discard";
            if constexpr (std::is_same_v<T, LirDropInst>) return "drop";
            if constexpr (std::is_same_v<T, LirBranchInst>) return "branch";
            if constexpr (std::is_same_v<T, LirGotoInst>) return "goto";
            if constexpr (std::is_same_v<T, LirScanInitInst>) return "scan init";
            if constexpr (std::is_same_v<T, LirIterNextInst>) return "iterator next";
            if constexpr (std::is_same_v<T, LirSwitchInst>) return "switch";
            if constexpr (std::is_same_v<T, LirTryInst>) return "try";
            if constexpr (std::is_same_v<T, LirChoiceMakeInst>) return "choice construction";
            if constexpr (std::is_same_v<T, LirBreakInst>) return "break";
            if constexpr (std::is_same_v<T, LirContinueInst>) return "continue";
            if constexpr (std::is_same_v<T, LirCallInst>) return "call";
            if constexpr (std::is_same_v<T, LirFieldInst>) return "field access";
            if constexpr (std::is_same_v<T, LirIndexInst>) return "index access";
            if constexpr (std::is_same_v<T, LirStrRangeViewInst>) return "Str range view";
            if constexpr (std::is_same_v<T, LirStoreIndexInst>) return "index store";
            if constexpr (std::is_same_v<T, LirUnaryInst>) return "unary";
            if constexpr (std::is_same_v<T, LirBinaryInst>) return "binary";
            return "defect";
        },
        inst);
}

namespace {

bool same_identifier(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(left[i])) !=
            std::tolower(static_cast<unsigned char>(right[i]))) {
            return false;
        }
    }
    return true;
}

const DirectCaseInfo* find_case(const DirectTypeInfo& choice, std::string_view variant) {
    for (const DirectCaseInfo& item : choice.cases) {
        if (same_identifier(item.name, variant)) {
            return &item;
        }
    }
    return nullptr;
}

void require_proven_safe(
    const FunctionContext& context, LirSafetyTag safety, const std::string& role) {
    if (safety != LirSafetyTag::ProvenSafe && safety != LirSafetyTag::None) {
        reject_admission(context.where() + ": " + role +
            " is not proven safe, so the native backend cannot compile it yet.");
    }
}

} // namespace

void validate_call(FunctionContext& context, const LirCallInst& call) {
    if (call.externalInfo.has_value()) {
        validate_external_call(context, call);
        return;
    }
    if (call.safety == LirSafetyTag::UnsafeBoundary) {
        reject_admission(context.where() + ": unsafe-boundary call '" + call.callee +
            "' is not supported by the native backend yet.");
    }
    if (call.kind == LirCallKind::Builtin) {
        validate_builtin_call(context, call);
        return;
    }
    if (call.builtinTag.has_value() || call.builtinReceiver.has_value()) {
        reject_admission(context.where() + ": call '" + call.callee +
            "' carries builtin metadata that the native backend does not support yet.");
    }
    if (call.kind == LirCallKind::Direct || call.kind == LirCallKind::ModuleDirect) {
        const LirFunction* callee = resolve_direct_callee(context.program, call.callee, call.calleeSymbol);
        if (callee == nullptr) {
            reject_admission(context.where() + ": direct call target '" + call.callee +
                "' does not resolve to exactly one supported function.");
        }
        if (call.args.size() != callee->params.size()) {
            reject_admission(context.where() + ": call '" + call.callee + "' passes " +
                std::to_string(call.args.size()) +
                (call.args.size() == 1 ? " argument to a function taking " : " arguments to a function taking ") +
                std::to_string(callee->params.size()) + ".");
        }
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            validate_value(context, call.args[i], callee->params[i].type, "call argument");
        }
        if (!direct_types_compatible(call.type, callee->returnType)) {
            reject_admission(context.where() + ": call '" + call.callee + "' declares type '" +
                call.type + "' but the callee returns '" + callee->returnType + "'.");
        }
        if (call.result.has_value() && normalize_direct_type(callee->returnType) == "Unit") {
            reject_admission(context.where() + ": call '" + call.callee +
                "' binds a result from a Unit return.");
        }
        return;
    }
    if (call.kind == LirCallKind::Runtime) {
        if (call.callee != "print" && call.callee != "println") {
            reject_admission(context.where() + ": runtime call '" + call.callee +
                "' is not supported by the native backend yet (only print/println).");
        }
        if (call.args.size() != 1) {
            reject_admission(context.where() + ": runtime call '" + call.callee +
                "' must take exactly one argument.");
        }
        if (normalize_direct_type(call.type) != "Unit" || call.result.has_value()) {
            reject_admission(context.where() + ": runtime call '" + call.callee +
                "' must return Unit without a bound result.");
        }
        const std::string effective =
            validate_value(context, call.args.front(), "", "runtime argument");
        const std::string printed = strip_direct_ref(effective);
        const auto printed_info = resolve_direct_type(context.program, printed);
        const bool printable = printed_info.has_value() &&
            (printed_info->kind == DirectTypeKind::Bool ||
             printed_info->kind == DirectTypeKind::Integer ||
             printed_info->kind == DirectTypeKind::Float ||
             printed_info->kind == DirectTypeKind::Str ||
             printed_info->kind == DirectTypeKind::String);
        if (!printable) {
            reject_admission(context.where() + ": runtime call '" + call.callee +
                "' cannot print a value of type '" + effective + "'.");
        }
        return;
    }
    reject_admission(context.where() + ": call '" + call.callee +
        "' is external/foreign, which the native backend does not support yet.");
}

void validate_binary(FunctionContext& context, const LirBinaryInst& binary) {
    static const std::unordered_set<std::string> arithmetic_ops = {
        "add", "sub", "mul", "div", "rem"};
    static const std::unordered_set<std::string> bitwise_ops = {
        "bit_and", "bit_or", "bit_xor", "shift_left", "shift_right"};
    static const std::unordered_set<std::string> comparison_ops = {
        "eq", "neq", "lt", "lte", "gt", "gte"};
    const bool is_arithmetic = arithmetic_ops.contains(binary.op);
    const bool is_bitwise = bitwise_ops.contains(binary.op);
    const bool is_comparison = comparison_ops.contains(binary.op);
    const bool is_range = binary.op == "range_exclusive" || binary.op == "range_inclusive";
    const bool is_membership = binary.op == "in";
    if (!is_arithmetic && !is_bitwise && !is_comparison && !is_range && !is_membership) {
        reject_admission(context.where() + ": binary op '" + binary.op +
            "' is not supported by the native backend yet.");
    }
    const DirectTypeInfo result_info =
        require_admitted_type(context, binary.type, "binary result");
    // Compound assignment through a ref mut view types the binary as
    // the view type; the operation itself is on the inner scalar.
    const std::string result_type = strip_direct_ref(result_info.normalized);
    if (is_range) {
        if (result_info.kind != DirectTypeKind::Range) {
            reject_admission(context.where() + ": binary op '" + binary.op +
                "' result type '" + binary.type + "' is not Range[T].");
        }
        validate_value(context, binary.left, result_info.element_type, "range start");
        validate_value(context, binary.right, result_info.element_type, "range end");
        return;
    }
    if (is_membership) {
        if (result_type != "Bool") {
            reject_admission(context.where() + ": binary op 'in' result type '" +
                binary.type + "' is not Bool.");
        }
        const DirectTypeInfo range =
            require_admitted_type(context, binary.right.type, "membership range");
        if (range.kind != DirectTypeKind::Range) {
            reject_admission(context.where() + ": binary op 'in' right operand type '" +
                binary.right.type + "' is not Range[T].");
        }
        validate_value(context, binary.left, range.element_type, "membership value");
        validate_value(context, binary.right, binary.right.type, "membership range");
        return;
    }
    if (is_arithmetic || is_bitwise) {
        if (is_bitwise && !is_direct_integer_type(result_type)) {
            reject_admission(context.where() + ": binary op '" + binary.op +
                "' result type '" + binary.type + "' is not an integer type.");
        }
        if (!is_direct_integer_type(result_type) && !is_direct_floating_type(result_type)) {
            reject_admission(context.where() + ": binary op '" + binary.op +
                "' result type '" + binary.type + "' is not numeric.");
        }
        if (binary.op == "rem" && is_direct_floating_type(result_type)) {
            reject_admission(context.where() + ": float remainder is not supported by the native backend yet.");
        }
        validate_value(context, binary.left, result_type, "binary left operand");
        validate_value(context, binary.right, result_type, "binary right operand");
        return;
    }
    if (result_type != "Bool") {
        reject_admission(context.where() + ": comparison '" + binary.op +
            "' result type '" + binary.type + "' is not Bool.");
    }
    // Effective operand type comes from the concrete side; literal sides adapt.
    std::string effective;
    for (const LirValue* side : {&binary.left, &binary.right}) {
        if (!is_literal_type_name(side->type) &&
            is_admitted_direct_type(context.program, side->type)) {
            const std::string side_type = strip_direct_ref(normalize_direct_type(side->type));
            if (!effective.empty() && effective != side_type &&
                !parse_integer_literal_value(side->text).has_value() &&
                !is_float_literal_text(side->text) && side->text != "true" &&
                side->text != "false" && !is_string_literal_text(side->text)) {
                reject_admission(context.where() + ": comparison '" + binary.op +
                    "' operands have mismatched types '" + effective + "' and '" +
                    side_type + "'.");
            }
            if (effective.empty()) {
                effective = side_type;
            }
        }
    }
    if (effective.empty()) {
        effective = (binary.left.type == "float literal" || binary.right.type == "float literal")
            ? "Float64"
            : "Int32";
    }
    const auto effective_info = resolve_direct_type(context.program, effective);
    const bool comparable = effective_info.has_value() &&
        (effective_info->kind == DirectTypeKind::Unit ||
         effective_info->kind == DirectTypeKind::Bool ||
         effective_info->kind == DirectTypeKind::Integer ||
         effective_info->kind == DirectTypeKind::Float ||
         effective_info->kind == DirectTypeKind::Str ||
         effective_info->kind == DirectTypeKind::Id);
    if (!comparable) {
        reject_admission(context.where() + ": comparison '" + binary.op +
            "' on type '" + effective + "' is not supported by the native backend yet.");
    }
    if (effective_info->kind == DirectTypeKind::Id &&
        binary.op != "eq" && binary.op != "neq") {
        reject_admission(context.where() + ": Id order comparison '" + binary.op +
            "' is not supported; Id[T] only compares with == and !=.");
    }
    if (effective == "Unit" && binary.op != "eq" && binary.op != "neq") {
        reject_admission(context.where() + ": Unit order comparison '" + binary.op +
            "' is not supported; Unit only compares with == and !=.");
    }
    if (effective == "Str" && binary.op != "eq" && binary.op != "neq") {
        reject_admission(context.where() + ": Str order comparison '" + binary.op +
            "' is not supported by the native backend yet.");
    }
    validate_value(context, binary.left, effective, "binary left operand");
    validate_value(context, binary.right, effective, "binary right operand");
}

namespace {

DirectFieldInfo require_field(
    FunctionContext& context, const LirValue& object, std::string_view field,
    const std::string& role) {
    const DirectTypeInfo object_info =
        require_admitted_type(context, object.type, role + " object");
    const std::string stripped = strip_direct_ref(object_info.normalized);
    const auto aggregate = resolve_direct_type(context.program, stripped);
    if (!aggregate.has_value() ||
        (aggregate->kind != DirectTypeKind::Tuple &&
         aggregate->kind != DirectTypeKind::Shape &&
         aggregate->kind != DirectTypeKind::Array)) {
        reject_admission(context.where() + ": " + role + " object type '" + object.type +
            "' is not a tuple, shape, or fixed array supported by the native backend yet.");
    }
    validate_value(context, object, object.type, role + " object");
    if (is_direct_ref_type(object_info.normalized)) {
        const std::string identity = binding_identity(object.bindingKey, object.text);
        const auto definition = lookup_definition(context, identity);
        // An address parameter points at the caller's aggregate; a
        // borrowed stack object holds the by-value copy; a borrow
        // payload binding (try_get Ok) holds the owner address. All
        // have an admitted address for field access.
        if (!definition.has_value() ||
            (!definition->is_address &&
             definition->kind != Definition::Kind::Object)) {
            reject_admission(context.where() + ": " + role + " object '" + object.text +
                "' is a borrowed aggregate without a supported address.");
        }
    }
    if (aggregate->kind == DirectTypeKind::Array) {
        // Array literal elements are numeric fields; synthesize the field
        // instead of materializing one entry per element.
        std::size_t index = 0;
        bool numeric = !field.empty();
        for (const char c : field) {
            if (c < '0' || c > '9') {
                numeric = false;
                break;
            }
            index = index * 10 + static_cast<unsigned>(c - '0');
            if (index >= aggregate->array_length) {
                numeric = false;
                break;
            }
        }
        if (!numeric) {
            reject_admission(context.where() + ": " + role + " field '" +
                std::string(field) + "' is not a valid element index for type '" +
                object.type + "'.");
        }
        // Stride from the resolved element type, matching the
        // Array layout in admission_types at every native width.
        const auto element =
            resolve_direct_type(context.program, aggregate->element_type);
        if (!element.has_value()) {
            reject_admission(context.where() + ": " + role + " element type '" +
                aggregate->element_type +
                "' is not supported by the native backend yet.");
        }
        return DirectFieldInfo{
            std::string(field), aggregate->element_type,
            index * element->size_bytes, element->size_bytes,
            element->align_bytes};
    }
    for (const DirectFieldInfo& item : aggregate->fields) {
        if (item.name == field) {
            return item;
        }
    }
    reject_admission(context.where() + ": " + role + " field '" + std::string(field) +
        "' does not exist on type '" + object.type + "'.");
}

} // namespace

void validate_field(FunctionContext& context, const LirFieldInst& field) {
    require_proven_safe(context, field.safety, "field access");
    if (field.address) {
        // Place address of a ref mut projection borrow: the result is
        // the view, and a shared-ref object cannot lend a mutable place.
        if (!starts_with(normalize_direct_type(field.type), "ref mut ")) {
            reject_admission(context.where() + ": field address result type '" +
                field.type + "' is not a ref mut view.");
        }
        const std::string object_type = normalize_direct_type(field.object.type);
        if (starts_with(object_type, "ref ") &&
            !starts_with(object_type, "ref mut ")) {
            reject_admission(context.where() + ": field address through shared ref '" +
                field.object.text + "' is not supported by the native backend yet.");
        }
    }
    const DirectFieldInfo info = require_field(context, field.object, field.field, "field access");
    if (info.type == "Unit") {
        reject_admission(context.where() + ": field access '" + field.field +
            "' of Unit type is not supported by the native backend yet.");
    }
    if (!direct_types_compatible(field.type, info.type)) {
        reject_admission(context.where() + ": field access '" + field.field +
            "' declares type '" + field.type + "' but the field has type '" + info.type + "'.");
    }
    require_admitted_type(context, field.type, "field result");
}

void validate_store_field(FunctionContext& context, const LirStoreFieldInst& store) {
    require_proven_safe(context, store.safety, "field store");
    const DirectFieldInfo info = require_field(context, store.object, store.field, "field store");
    if (info.type == "Unit") {
        reject_admission(context.where() + ": field store '" + store.field +
            "' of Unit type is not supported by the native backend yet.");
    }
    const std::string identity = binding_identity(store.object.bindingKey, store.object.text);
    const auto definition = lookup_definition(context, identity);
    if (!definition.has_value() ||
        (definition->kind != Definition::Kind::Object &&
         definition->kind != Definition::Kind::Param &&
         !definition->is_address)) {
        reject_admission(context.where() + ": field store object '" + store.object.text +
            "' does not resolve to a stack object, parameter, or address "
            "place (Arena/Pool get_mut result, field/index address).");
    }
    // Mutability/address: storing through a shared ref, or into a
    // by-value parameter aggregate (a spill copy), silently mutates
    // the wrong memory. Only a stack object, an address parameter,
    // a ref mut parameter, or an address place (get_mut result,
    // field/index address, ref payload binding) has a real target.
    const std::string object_type = normalize_direct_type(store.object.type);
    if (object_type.rfind("ref ", 0) == 0 &&
        object_type.rfind("ref mut ", 0) != 0) {
        reject_admission(context.where() + ": field store through shared ref '" +
            store.object.text + "' is not supported by the native backend yet.");
    }
    if (definition->kind == Definition::Kind::Param &&
        !definition->is_address) {
        // A ref mut parameter only carries the caller's address for
        // shape/choice aggregates; for tuple/array/scalar inners it is
        // a by-value copy, so a field store would silently mutate a
        // spill (maturity K14). Reject instead of losing the store.
        reject_admission(context.where() + ": field store into by-value parameter '" +
            store.object.text + "' would mutate a copy instead of the caller's value, so the native backend does not support it yet.");
    }
    validate_value(context, store.value, info.type, "field store value");
}

void validate_choice_make(FunctionContext& context, const LirChoiceMakeInst& make) {
    // A choice stored through a borrow field carries the ref mut
    // spelling of its type (tail_node.next = Some(id)).
    const DirectTypeInfo choice = require_admitted_type(
        context, strip_direct_ref(normalize_direct_type(make.type)), "choice construction");
    if (choice.kind != DirectTypeKind::Choice) {
        reject_admission(context.where() + ": choice construction type '" + make.type +
            "' is not a choice type supported by the native backend yet.");
    }
    const DirectCaseInfo* item = find_case(choice, make.variantName);
    if (item == nullptr) {
        reject_admission(context.where() + ": choice construction variant '" +
            make.variantName + "' does not exist on type '" + make.type + "'.");
    }
    if (make.payloads.size() != item->payload_types.size()) {
        reject_admission(context.where() + ": choice construction '" + make.variantName +
            "' passes " + std::to_string(make.payloads.size()) +
            (make.payloads.size() == 1 ? " payload value to a variant taking " : " payload values to a variant taking ") +
            std::to_string(item->payload_types.size()) + ".");
    }
    for (std::size_t i = 0; i < make.payloads.size(); ++i) {
        if (item->payload_types[i] == "Unit") {
            reject_admission(context.where() + ": choice construction '" + make.variantName +
                "' Unit payload is not supported by the native backend yet.");
        }
        validate_value(context, make.payloads[i], item->payload_types[i], "choice payload");
    }
}

void validate_switch(FunctionContext& context, const LirSwitchInst& switch_inst) {
    // A lone irrefutable case is a plain block; LIR lowering already
    // turns it into a goto, so this only guards hand-built LIR.
    if (switch_inst.cases.size() == 1 && switch_inst.cases.front().tag == "_" &&
        switch_inst.cases.front().bindings.empty()) {
        validate_value(context, switch_inst.value, switch_inst.value.type, "switch value");
        return;
    }
    const DirectTypeInfo choice = require_admitted_type(
        context, strip_direct_ref(normalize_direct_type(switch_inst.value.type)),
        "switch value");
    if (choice.kind != DirectTypeKind::Choice) {
        reject_admission(context.where() + ": switch value type '" + switch_inst.value.type +
            "' is not a choice type supported by the native backend yet.");
    }
    validate_value(context, switch_inst.value, switch_inst.value.type, "switch value");
    std::unordered_set<std::string> seen_tags;
    std::unordered_set<std::string> binding_targets;
    for (const LirSwitchCase& item : switch_inst.cases) {
        if (!seen_tags.insert(item.tag).second) {
            reject_admission(context.where() + ": switch repeats case '" + item.tag + "'.");
        }
        if (item.tag == "_") {
            if (!item.bindings.empty()) {
                reject_admission(context.where() +
                    ": switch wildcard case carries payload bindings.");
            }
            continue;
        }
        const DirectCaseInfo* case_info = nullptr;
        for (const DirectCaseInfo& candidate : choice.cases) {
            if (candidate.name == item.tag) {
                case_info = &candidate;
                break;
            }
        }
        if (case_info == nullptr) {
            reject_admission(context.where() + ": switch case '" + item.tag +
                "' does not exist on type '" + switch_inst.value.type + "'.");
        }
        // Zero bindings is a tag-only test (the `is` operator
        // desugar, or a pick branch that ignores the payload);
        // otherwise every payload must be bound exactly once.
        if (!item.bindings.empty() &&
            item.bindings.size() != case_info->payload_types.size()) {
            reject_admission(context.where() + ": switch case '" + item.tag + "' binds " +
                std::to_string(item.bindings.size()) +
                (item.bindings.size() == 1 ? " name for " : " names for ") +
                std::to_string(case_info->payload_types.size()) +
                (case_info->payload_types.size() == 1 ? " payload value." : " payload values."));
        }
        if (!item.bindingKeys.empty() && item.bindingKeys.size() != item.bindings.size()) {
            reject_admission(context.where() + ": switch case '" + item.tag +
                "' binding identities do not match its bindings.");
        }
        for (const std::string& payload_type : case_info->payload_types) {
            if (payload_type == "Unit" && !item.bindings.empty()) {
                reject_admission(context.where() + ": switch case '" + item.tag +
                    "' Unit payload binding is not supported by the native backend yet.");
            }
        }
        if (!item.bindings.empty() &&
            (!binding_targets.insert(item.targetLabel).second ||
             item.targetLabel == switch_inst.defaultLabel)) {
            reject_admission(context.where() + ": switch case '" + item.tag +
                "' binding target '" + item.targetLabel +
                "' is shared with another case or the default.");
        }
    }
}

void validate_try(FunctionContext& context, const LirTryInst& try_inst) {
    if (try_inst.autoPropagate) {
        // The frontend lowers auto-propagate to an explicit fail block so
        // ownership cleanup runs; a synthetic propagate here would skip it.
        reject_admission(context.where() +
            ": automatic `try` propagation is not supported by the native backend yet.");
    }
    const DirectTypeInfo choice = require_admitted_type(
        context, strip_direct_ref(normalize_direct_type(try_inst.value.type)), "try value");
    if (choice.kind != DirectTypeKind::Choice) {
        reject_admission(context.where() + ": try value type '" + try_inst.value.type +
            "' is not a choice type supported by the native backend yet.");
    }
    const DirectCaseInfo* ok = find_case(choice, "Ok");
    const DirectCaseInfo* fail = find_case(choice, "Fail");
    if (ok == nullptr || fail == nullptr || ok->payload_types.size() != 1 ||
        fail->payload_types.size() != 1) {
        reject_admission(context.where() + ": try value type '" + try_inst.value.type +
            "' does not define Ok(T) and Fail(E) variants.");
    }
    if (ok->payload_types.front() == "Unit" || fail->payload_types.front() == "Unit") {
        reject_admission(context.where() +
            ": `try` on a Result with a Unit payload is not supported by the native backend yet.");
    }
    if (try_inst.okName.empty() || try_inst.failName.empty() || try_inst.failLabel.empty()) {
        reject_admission(context.where() + ": try has an empty binding or fail label.");
    }
    if (!try_inst.successLabel.empty() && try_inst.successLabel == try_inst.failLabel) {
        reject_admission(context.where() + ": try success and fail labels coincide.");
    }
    validate_value(context, try_inst.value, try_inst.value.type, "try value");
}

void validate_str_range_view(FunctionContext& context, const LirStrRangeViewInst& view) {
    if (view.safeResult) {
        if (!direct_types_compatible(view.type, "Maybe[ref Str]")) {
            reject_admission(context.where() + ": safe Str range view declares type '" +
                view.type + "' but 'Maybe[ref Str]' is required.");
        }
        const DirectTypeInfo maybe =
            require_admitted_type(context, view.type, "safe Str range view result");
        // The builder constructs Some/None by name; the choice must
        // actually have that structure.
        const DirectCaseInfo* some = find_case(maybe, "Some");
        const DirectCaseInfo* none = find_case(maybe, "None");
        if (maybe.kind != DirectTypeKind::Choice || maybe.cases.size() != 2 ||
            some == nullptr || none == nullptr ||
            some->payload_types.size() != 1 ||
            !direct_types_compatible(some->payload_types.front(), "Str") ||
            !none->payload_types.empty()) {
            reject_admission(context.where() + ": safe Str range view type '" +
                view.type + "' does not define Some(Str) and None variants.");
        }
    } else if (!direct_types_compatible(view.type, "ref Str")) {
        reject_admission(context.where() + ": Str range view declares type '" + view.type +
            "' but 'ref Str' is required.");
    }
    validate_value(context, view.receiver, "Str", "Str range receiver");
    if (normalize_direct_type(view.range.type) != "Range[Int32]") {
        reject_admission(context.where() + ": Str range view range type '" + view.range.type +
            "' is not supported by the native backend yet (only Range[Int32]).");
    }
    validate_value(context, view.range, "Range[Int32]", "Str range");
}

} // namespace admission_detail

} // namespace claw::codegen::direct
