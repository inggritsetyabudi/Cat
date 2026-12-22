#include "claw_backend/codegen/direct/admission_internal.h"

#include <string>
#include <string_view>
#include <unordered_set>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

namespace {

// A borrow capture copies the captured bits into a stack
// environment with a null drop header, and the `fn(A) -> R` type
// does not distinguish borrow from move captures, so a borrow
// closure can still escape through a parameter into storage.
// Only a plain value (scalar, Id, Range, or an aggregate of plain
// values) is safe under that copy: it owns nothing and points at
// nothing, so the copy is the value wherever the closure goes.
bool is_plain_capture_type(
    const DirectProgram& program, const std::string& type,
    std::unordered_set<std::string>& visiting) {
    const auto info = resolve_direct_type(program, type);
    if (!info.has_value() || info->owned_drop || info->size_bytes == 0) {
        return false;
    }
    switch (info->kind) {
    case DirectTypeKind::Bool:
    case DirectTypeKind::Integer:
    case DirectTypeKind::Float:
    case DirectTypeKind::Id:
    case DirectTypeKind::Range:
        return true;
    case DirectTypeKind::Array:
        return is_plain_capture_type(program, info->element_type, visiting);
    case DirectTypeKind::Tuple:
    case DirectTypeKind::Shape: {
        if (!visiting.insert(info->normalized).second) {
            return true; // recursive plain shape: no drop, no view
        }
        for (const DirectFieldInfo& field : info->fields) {
            if (!is_plain_capture_type(program, field.type, visiting)) {
                return false;
            }
        }
        return true;
    }
    case DirectTypeKind::Choice: {
        if (!visiting.insert(info->normalized).second) {
            return true;
        }
        for (const DirectCaseInfo& item : info->cases) {
            for (const std::string& payload : item.payload_types) {
                if (!is_plain_capture_type(program, payload, visiting)) {
                    return false;
                }
            }
        }
        return true;
    }
    default:
        return false;
    }
}

// A `move` capture owns its environment slot on the heap and the
// environment drop drops the capture exactly once, so any
// natively resolved owned/aggregate type may be captured by
// `move` -- except borrowed storage anywhere inside it (Str,
// Span, a `ref` field): the frontend already rejects a `move`
// capture of a view binding, and this keeps a view nested in an
// aggregate from dangling inside an escaping environment. A
// nested `fn` value is owned (its own environment drops with
// this one), so it is admitted.
bool contains_borrowed_storage(
    const DirectProgram& program, const std::string& type,
    std::unordered_set<std::string>& visiting) {
    const auto info = resolve_direct_type(program, type);
    if (!info.has_value()) {
        return true;
    }
    switch (info->kind) {
    case DirectTypeKind::Str:
    case DirectTypeKind::Span:
    case DirectTypeKind::Ref:
        return true;
    case DirectTypeKind::Array:
    case DirectTypeKind::Vec:
    case DirectTypeKind::Anchor:
    case DirectTypeKind::Arena:
    case DirectTypeKind::Pool:
        return contains_borrowed_storage(program, info->element_type, visiting);
    case DirectTypeKind::Tuple:
    case DirectTypeKind::Shape: {
        if (!visiting.insert(info->normalized).second) {
            return false; // cycle through an owned indirection
        }
        for (const DirectFieldInfo& field : info->fields) {
            if (contains_borrowed_storage(program, field.type, visiting)) {
                return true;
            }
        }
        return false;
    }
    case DirectTypeKind::Choice: {
        if (!visiting.insert(info->normalized).second) {
            return false;
        }
        for (const DirectCaseInfo& item : info->cases) {
            for (const std::string& payload : item.payload_types) {
                if (contains_borrowed_storage(program, payload, visiting)) {
                    return true;
                }
            }
        }
        return false;
    }
    default:
        return false;
    }
}

[[noreturn]] void reject_staged_capture(
    const FunctionContext& context, const std::string& tag,
    const std::string& capture_type, bool is_move) {
    reject_admission(context.where() + ": builtin '" + tag +
        "' capture type '" + capture_type +
        "' is not supported by the native backend yet: closure "
        "lowering admits scalar and plain-aggregate borrow "
        "captures and owned/aggregate `move` captures in this "
        "slice; " +
        (is_move
             ? "a `move` capture of borrowed storage (Str, Span, or "
               "a view field) and zero-size captures are staged. "
               "Hint: capture the owning value by `move`, or use a "
               "named `fn` with explicit parameters today."
             : "a borrow capture of an owned value is staged, "
               "because the `fn(A) -> R` type does not yet "
               "distinguish borrow from move captures and the "
               "closure could escape its owner. Hint: write "
               "`move |...| ...` to take ownership of the capture "
               "today."));
}

// Backstop for the frontend capture rules, at the one place the
// outlined body and the environment spelling meet: a capture
// that arrives by value (not `ref mut` into its environment
// slot) must not be mutated or moved out of inside the body.
// The frontend marks assignment, field/index assignment,
// `ref mut` lending, and `ref mut self` method calls as capture
// mutations and rejects moving an owned capture out; if any of
// those ever reach admission unmarked, the per-call copy would
// lose the mutation, alias the environment storage, or drop
// twice, so admission rejects by name instead of lowering it.
void validate_capture_use(
    FunctionContext& context, const LirFunction& outlined,
    std::size_t capture_index, const std::string& capture_type,
    bool owned_drop) {
    const LirParam& param = outlined.params[capture_index];
    const std::string identity =
        binding_identity(param.bindingKey, param.name);
    const auto is_capture = [&](const LirValue& value) {
        return binding_identity(value.bindingKey, value.text) == identity;
    };
    const auto reject = [&](const std::string& what) {
        reject_admission(context.where() + ": closure capture '" +
            param.name + "' of type '" + capture_type + "' is " + what +
            " inside the closure body, which is not supported by "
            "the native backend yet: a capture that is not spelled "
            "`ref mut` arrives as a per-call copy, so mutating or "
            "moving it would lose the write or drop the value "
            "twice. Hint: declare the captured binding with `var` "
            "and capture it by `move` so the mutation lands in the "
            "closure environment, or clone the capture inside the "
            "closure today.");
    };
    for (const LirBlock& block : outlined.blocks) {
        for (const LirInst& inst : block.insts) {
            if (const auto* store = std::get_if<LirStoreInst>(&inst)) {
                if (binding_identity(
                        store->targetBindingKey, store->target) == identity) {
                    reject("assigned to");
                }
                if (owned_drop && is_capture(store->value)) {
                    reject("moved into another binding");
                }
            } else if (
                const auto* field = std::get_if<LirStoreFieldInst>(&inst)) {
                if (is_capture(field->object)) {
                    reject("mutated through a field assignment");
                }
                if (owned_drop && is_capture(field->value)) {
                    reject("moved into a field");
                }
            } else if (
                const auto* index = std::get_if<LirStoreIndexInst>(&inst)) {
                if (is_capture(index->object)) {
                    reject("mutated through an index assignment");
                }
                if (owned_drop && is_capture(index->value)) {
                    reject("moved into an element");
                }
            } else if (const auto* drop = std::get_if<LirDropInst>(&inst)) {
                if (binding_identity(drop->bindingKey, drop->name) ==
                    identity) {
                    reject("dropped");
                }
            } else if (
                const auto* choice = std::get_if<LirChoiceMakeInst>(&inst)) {
                if (owned_drop) {
                    for (const LirValue& payload : choice->payloads) {
                        if (is_capture(payload)) {
                            reject("moved into a choice payload");
                        }
                    }
                }
            } else if (
                const auto* ret = std::get_if<LirReturnInst>(&inst)) {
                if (owned_drop && is_capture(ret->value)) {
                    reject("returned");
                }
            } else if (
                const auto* discard = std::get_if<LirDiscardInst>(&inst)) {
                if (owned_drop && is_capture(discard->value)) {
                    reject("discarded");
                }
            } else if (
                const auto* switch_inst = std::get_if<LirSwitchInst>(&inst)) {
                if (owned_drop && is_capture(switch_inst->value)) {
                    reject("picked apart");
                }
            } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                const std::string tag = call->builtinTag.value_or("");
                if (call->builtinReceiver.has_value() &&
                    is_capture(*call->builtinReceiver) &&
                    (starts_with(
                         normalize_direct_type(call->builtinReceiver->type),
                         "ref mut ") ||
                     tag.find(".push") != std::string::npos ||
                     tag.find(".pop") != std::string::npos ||
                     tag.find(".alloc") != std::string::npos ||
                     tag.find(".reset") != std::string::npos ||
                     tag.find(".get_mut") != std::string::npos ||
                     tag.find(".replace") != std::string::npos ||
                     tag.find(".insert") != std::string::npos ||
                     tag.find(".remove") != std::string::npos ||
                     tag.find(".clear") != std::string::npos ||
                     tag.find(".take") != std::string::npos)) {
                    reject("mutated through a method call");
                }
                // print/println and f-string interpolation borrow
                // their argument; a nested borrow capture copies
                // plain bits (an owned nested borrow capture is
                // rejected at its own creation). Every other
                // by-value owned argument moves the capture out.
                const bool borrowing_call = call->callee == "print" ||
                    call->callee == "println" || tag == "FString.format" ||
                    tag == "Closure.create";
                for (const LirValue& arg : call->args) {
                    if (!is_capture(arg)) {
                        continue;
                    }
                    if (starts_with(
                            normalize_direct_type(arg.type), "ref mut ")) {
                        reject("lent out as `ref mut`");
                    }
                    if (owned_drop && !borrowing_call &&
                        normalize_direct_type(arg.type) ==
                            normalize_direct_type(capture_type)) {
                        reject("moved into a call");
                    }
                }
            }
        }
    }
}

void validate_closure_create(
    FunctionContext& context, const LirCallInst& call, const std::string& tag) {
    const bool is_move = tag == "Closure.create_move";
    if (call.builtinReceiver.has_value() || !call.result.has_value()) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' must bind a result and take no receiver value.");
    }
    const DirectTypeInfo result =
        require_admitted_type(context, call.type, "builtin result");
    if (result.kind != DirectTypeKind::Fn) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' result type '" + call.type +
            "' is not a supported `fn(A) -> R` closure type (scalar/Str "
            "parameters and a scalar/Str/Unit return). Hint: keep the "
            "closure signature scalar, or use a named `fn` today.");
    }
    const LirFunction* outlined =
        resolve_direct_callee(context.program, call.callee, call.calleeSymbol);
    if (outlined == nullptr || !starts_with(outlined->name, "closure#")) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' does not name an outlined closure body.");
    }
    if (outlined->params.size() !=
        call.args.size() + result.fn_param_types.size()) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' outlined body takes " +
            std::to_string(outlined->params.size()) +
            " parameters for " + std::to_string(call.args.size()) +
            " captures and " +
            std::to_string(result.fn_param_types.size()) +
            " closure parameters.");
    }
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        const LirValue& capture = call.args[i];
        const std::string capture_type = normalize_direct_type(capture.type);
        const bool mutated = starts_with(capture_type, "ref mut ");
        const std::string inner_type = strip_direct_ref(capture_type);
        const auto inner = resolve_direct_type(context.program, inner_type);
        std::unordered_set<std::string> visiting;
        const bool admitted = inner.has_value() &&
            inner->size_bytes != 0 &&
            (!is_direct_ref_type(capture_type) || mutated) &&
            (is_move
                 ? !contains_borrowed_storage(
                       context.program, inner_type, visiting)
                 : is_plain_capture_type(
                       context.program, inner_type, visiting));
        if (!admitted) {
            reject_staged_capture(context, tag, capture.type, is_move);
        }
        if (mutated && !is_move) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' mutated capture '" + capture.text +
                "' requires a `move` closure.");
        }
        if (mutated && starts_with(context.function.name, "closure#")) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' mutated capture '" + capture.text +
                "' inside another closure is not supported by the "
                "native backend yet: nested mutated captures are "
                "staged. Hint: mutate a scalar in the outer function "
                "and capture it by `move` there today.");
        }
        validate_value(context, capture, inner_type, "closure capture");
        if (normalize_direct_type(outlined->params[i].type) != capture_type) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' capture '" + capture.text + "' type '" + capture.type +
                "' does not match the outlined body parameter type '" +
                outlined->params[i].type + "'.");
        }
        if (!mutated) {
            validate_capture_use(
                context, *outlined, i, inner_type, inner->owned_drop);
        }
    }
    for (std::size_t i = 0; i < result.fn_param_types.size(); ++i) {
        const LirParam& param = outlined->params[call.args.size() + i];
        if (normalize_direct_type(param.type) != result.fn_param_types[i]) {
            reject_admission(context.where() + ": builtin '" + tag +
                "' outlined body parameter '" + param.name + "' type '" +
                param.type + "' does not match the closure type '" +
                call.type + "'.");
        }
    }
    if (normalize_direct_type(outlined->returnType) != result.fn_return_type) {
        reject_admission(context.where() + ": builtin '" + tag +
            "' outlined body return type '" + outlined->returnType +
            "' does not match the closure type '" + call.type + "'.");
    }
}

void validate_closure_call(FunctionContext& context, const LirCallInst& call) {
    if (!call.builtinReceiver.has_value()) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' has no closure receiver value.");
    }
    const LirValue& receiver = *call.builtinReceiver;
    // A borrowed closure receiver (`ref fn(A) -> R` through a
    // `ref Holder` field or a ref parameter) calls through a copy
    // of the fat pointer; the signature is the inner type.
    const DirectTypeInfo receiver_type = require_admitted_type(
        context, strip_direct_ref(normalize_direct_type(receiver.type)),
        "closure receiver");
    if (receiver_type.kind != DirectTypeKind::Fn) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' receiver type '" + receiver.type +
            "' is not a supported `fn(A) -> R` closure type (scalar/Str "
            "parameters and a scalar/Str/Unit return).");
    }
    validate_value(context, receiver, receiver.type, "closure receiver");
    if (call.args.size() != receiver_type.fn_param_types.size()) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' passes " +
            std::to_string(call.args.size()) +
            " argument(s) to a closure taking " +
            std::to_string(receiver_type.fn_param_types.size()) + ".");
    }
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        validate_value(
            context, call.args[i], receiver_type.fn_param_types[i],
            "closure call argument");
    }
    if (!direct_types_compatible(call.type, receiver_type.fn_return_type)) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' declares type '" + call.type +
            "' but the closure returns '" + receiver_type.fn_return_type +
            "'.");
    }
    if (receiver_type.fn_return_type == "Unit" && call.result.has_value()) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' binds a result from a Unit return.");
    }
    if (receiver_type.fn_return_type != "Unit" && !call.result.has_value()) {
        reject_admission(context.where() +
            ": builtin 'Closure.call' does not bind its result.");
    }
}

} // namespace

void validate_closure_builtin(
    FunctionContext& context, const LirCallInst& call, const std::string& tag) {
    if (tag == "Closure.create" || tag == "Closure.create_move") {
        validate_closure_create(context, call, tag);
        return;
    }
    if (tag == "Closure.call") {
        validate_closure_call(context, call);
        return;
    }
    reject_admission(context.where() + ": builtin '" + tag +
        "' is not supported by the native backend yet: closure "
        "lowering admits scalar/plain borrow captures, "
        "owned/aggregate `move` captures, and scalar/Str "
        "signatures in this slice. Hint: use a named `fn` today.");
}

void validate_closure_return(
    FunctionContext& context, const LirReturnInst& return_inst) {
    const std::string identity =
        binding_identity(return_inst.value.bindingKey, return_inst.value.text);
    for (const LirBlock& block : context.function.blocks) {
        for (const LirInst& inst : block.insts) {
            const auto* call = std::get_if<LirCallInst>(&inst);
            if (call == nullptr || !call->result.has_value() ||
                *call->result != identity) {
                continue;
            }
            const std::string tag = call->builtinTag.value_or("");
            if (tag == "Closure.create_move" ||
                (tag == "Closure.create" && call->args.empty()) ||
                (tag.empty() &&
                 (call->kind == LirCallKind::Direct ||
                  call->kind == LirCallKind::ModuleDirect))) {
                return;
            }
            break;
        }
    }
    reject_admission(context.where() + ": returning closure value '" +
        return_inst.value.text +
        "' is not supported by the native backend yet: only a "
        "`move` closure literal, a non-capturing closure literal, or "
        "a direct call result may be returned in this slice, so a "
        "borrow-capture closure cannot escape its creator. Hint: "
        "return the `move |...| ...` literal directly today.");
}

} // namespace admission_detail

} // namespace claw::codegen::direct
