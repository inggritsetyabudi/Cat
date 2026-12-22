#include "claw_backend/codegen/direct/admission_internal.h"

#include <string>
#include <string_view>

namespace claw::codegen::direct {

using namespace claw::frontend;
using namespace admission_detail;

namespace admission_detail {

namespace {

bool is_scalar_capture_kind(DirectTypeKind kind) {
    return kind == DirectTypeKind::Bool ||
        kind == DirectTypeKind::Integer ||
        kind == DirectTypeKind::Float;
}

[[noreturn]] void reject_staged_capture(
    const FunctionContext& context, const std::string& tag,
    const std::string& capture_type) {
    reject_admission(context.where() + ": builtin '" + tag +
        "' capture type '" + capture_type +
        "' is not supported by the native backend yet: closure "
        "lowering admits scalar captures (Bool, Char, integers, "
        "Float32/Float64) in this slice; owned and aggregate "
        "captures are staged. Hint: capture a scalar copy, or use "
        "a named `fn` with explicit parameters today.");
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
        if (!inner.has_value() || !is_scalar_capture_kind(inner->kind) ||
            (is_direct_ref_type(capture_type) && !mutated)) {
            reject_staged_capture(context, tag, capture.type);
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
        "lowering admits scalar captures and scalar/Str signatures "
        "in this slice. Hint: use a named `fn` today.");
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
