#include "claw_backend/codegen/direct/builder_internal.h"

#include "claw_backend/codegen/direct/types.h"
#include "claw_backend/codegen/llvm.h"

#include <llvm/ADT/APInt.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>
#include <llvm/TargetParser/Triple.h>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace claw::codegen::direct {
namespace {

llvm::GlobalValue::LinkageTypes linkage_of(LinkageKind linkage) {
    return linkage == LinkageKind::Internal ? llvm::GlobalValue::InternalLinkage
                                            : llvm::GlobalValue::ExternalLinkage;
}

} // namespace

void FunctionBuilder::emit_defect_call(
    llvm::Function* defect, const std::vector<llvm::Value*>& args) {
    llvm::CallInst* defect_call = builder.CreateCall(defect, args);
    defect_call->setDoesNotReturn();
    builder.CreateUnreachable();
}

void FunctionBuilder::emit_defect_branch(
    llvm::Value* condition, llvm::Function* defect, std::string_view prefix) {
    llvm::BasicBlock* fail_block = inline_block(std::string(prefix) + ".fail");
    llvm::BasicBlock* ok_block = inline_block(std::string(prefix) + ".ok");
    builder.CreateCondBr(condition, fail_block, ok_block);
    builder.SetInsertPoint(fail_block);
    llvm::CallInst* defect_call = builder.CreateCall(defect, {});
    defect_call->setDoesNotReturn();
    builder.CreateUnreachable();
    builder.SetInsertPoint(ok_block);
}

IntegerArithmeticResult FunctionBuilder::emit_integer_arithmetic(
    std::string_view op, std::string_view type_text, llvm::Value* left,
    llvm::Value* right, IntegerOverflowMode mode, const std::string& result_name) {
    llvm::Type* type = llvm_type(type_text);
    const unsigned width = direct_integer_bit_width(type_text);
    const bool is_signed = is_signed_direct_integer_type(type_text);
    llvm::Value* zero = llvm::ConstantInt::get(type, 0);
    llvm::Value* minimum = llvm::ConstantInt::get(
        module_builder.context,
        is_signed ? llvm::APInt::getSignedMinValue(width) : llvm::APInt(width, 0));
    llvm::Value* maximum = llvm::ConstantInt::get(
        module_builder.context,
        is_signed ? llvm::APInt::getSignedMaxValue(width)
                  : llvm::APInt::getAllOnes(width));

    if (op == "add" || op == "sub" || op == "mul") {
        const llvm::Intrinsic::ID intrinsic =
            op == "add" ? (is_signed ? llvm::Intrinsic::sadd_with_overflow
                                     : llvm::Intrinsic::uadd_with_overflow)
            : op == "sub" ? (is_signed ? llvm::Intrinsic::ssub_with_overflow
                                       : llvm::Intrinsic::usub_with_overflow)
                          : (is_signed ? llvm::Intrinsic::smul_with_overflow
                                       : llvm::Intrinsic::umul_with_overflow);
        llvm::Function* with_overflow = llvm::Intrinsic::getOrInsertDeclaration(
            module_builder.module.get(), intrinsic, {type});
        llvm::Value* pair = builder.CreateCall(
            with_overflow, {left, right},
            temp_name("overflow." + std::string(op) + ".pair"));
        llvm::Value* wrapped = builder.CreateExtractValue(
            pair, {0},
            mode == IntegerOverflowMode::Saturating
                ? temp_name("overflow." + std::string(op) + ".wrapped")
                : result_name);
        llvm::Value* overflow = builder.CreateExtractValue(
            pair, {1}, temp_name("overflow." + std::string(op) + ".bit"));
        switch (mode) {
        case IntegerOverflowMode::Checked:
            emit_defect_branch(
                overflow, module_builder.integer_overflow_function(),
                "overflow." + std::string(op));
            return {wrapped, nullptr};
        case IntegerOverflowMode::Wrapping:
        case IntegerOverflowMode::Maybe:
            return {wrapped, mode == IntegerOverflowMode::Maybe ? overflow : nullptr};
        case IntegerOverflowMode::Saturating: {
            llvm::Value* clamp = maximum;
            if (op == "sub" && !is_signed) {
                clamp = zero;
            } else if (is_signed && op != "mul") {
                // add/sub overflow keeps the left operand's sign.
                llvm::Value* left_negative = builder.CreateICmpSLT(
                    left, zero, temp_name("overflow.saturate.negative"));
                clamp = builder.CreateSelect(
                    left_negative, minimum, maximum,
                    temp_name("overflow.saturate.clamp"));
            } else if (is_signed) {
                llvm::Value* signs_differ = builder.CreateICmpNE(
                    builder.CreateICmpSLT(
                        left, zero, temp_name("overflow.saturate.left.negative")),
                    builder.CreateICmpSLT(
                        right, zero, temp_name("overflow.saturate.right.negative")),
                    temp_name("overflow.saturate.signs.differ"));
                clamp = builder.CreateSelect(
                    signs_differ, minimum, maximum,
                    temp_name("overflow.saturate.clamp"));
            }
            return {builder.CreateSelect(overflow, clamp, wrapped, result_name),
                    nullptr};
        }
        }
    }

    // div / rem: a zero divisor never reaches the instruction (safe
    // divisor 1), and neither does MIN / -1 or MIN % -1.
    llvm::Value* is_zero =
        builder.CreateICmpEQ(right, zero, temp_name("div.zero"));
    llvm::Value* signed_overflow = nullptr;
    if (is_signed) {
        llvm::Value* is_min =
            builder.CreateICmpEQ(left, minimum, temp_name("div.is.min"));
        llvm::Value* is_minus_one = builder.CreateICmpEQ(
            right,
            llvm::ConstantInt::get(
                module_builder.context, llvm::APInt::getAllOnes(width)),
            temp_name("div.is.minus.one"));
        signed_overflow =
            builder.CreateAnd(is_min, is_minus_one, temp_name("div.overflow"));
    }
    llvm::Value* invalid_divisor = signed_overflow == nullptr
        ? is_zero
        : builder.CreateOr(is_zero, signed_overflow, temp_name("div.invalid"));
    llvm::Value* safe_right = builder.CreateSelect(
        invalid_divisor, llvm::ConstantInt::get(type, 1), right,
        temp_name("div.safe.divisor"));
    const bool needs_select =
        (signed_overflow != nullptr &&
         !(mode == IntegerOverflowMode::Checked && op == "div")) ||
        (mode == IntegerOverflowMode::Maybe && op == "div");
    const std::string raw_name =
        needs_select ? temp_name(std::string(op) + ".result") : result_name;
    llvm::Value* raw = nullptr;
    if (op == "div") {
        raw = is_signed ? builder.CreateSDiv(left, safe_right, raw_name)
                        : builder.CreateUDiv(left, safe_right, raw_name);
    } else {
        raw = is_signed ? builder.CreateSRem(left, safe_right, raw_name)
                        : builder.CreateURem(left, safe_right, raw_name);
    }
    if (mode == IntegerOverflowMode::Maybe) {
        if (op == "div") {
            return {builder.CreateSelect(invalid_divisor, zero, raw, result_name),
                    invalid_divisor};
        }
        // MIN % -1 is exactly 0, in range: Some(0), never srem.
        llvm::Value* value = signed_overflow == nullptr
            ? raw
            : builder.CreateSelect(signed_overflow, zero, raw, result_name);
        return {value, is_zero};
    }
    emit_defect_branch(
        is_zero, module_builder.division_by_zero_function(), "div.zero");
    if (op == "rem") {
        llvm::Value* value = signed_overflow == nullptr
            ? raw
            : builder.CreateSelect(signed_overflow, zero, raw, result_name);
        return {value, nullptr};
    }
    if (signed_overflow == nullptr) {
        return {raw, nullptr};
    }
    if (mode == IntegerOverflowMode::Checked) {
        // MIN / -1 is overflow (PRD section 22 point 13), not a wrap.
        emit_defect_branch(
            signed_overflow, module_builder.integer_overflow_function(),
            "div.overflow");
        return {raw, nullptr};
    }
    llvm::Value* clamp =
        mode == IntegerOverflowMode::Saturating ? maximum : minimum;
    return {builder.CreateSelect(signed_overflow, clamp, raw, result_name),
            nullptr};
}

IntegerArithmeticResult FunctionBuilder::emit_integer_negation(
    std::string_view type_text, llvm::Value* operand, IntegerOverflowMode mode,
    const std::string& result_name) {
    llvm::Type* type = llvm_type(type_text);
    const unsigned width = direct_integer_bit_width(type_text);
    const bool is_signed = is_signed_direct_integer_type(type_text);
    llvm::Value* zero = llvm::ConstantInt::get(type, 0);
    // Signed: only MIN has no representable negation. Unsigned: any
    // nonzero operand negates below zero.
    llvm::Value* overflow = is_signed
        ? builder.CreateICmpEQ(
              operand,
              llvm::ConstantInt::get(
                  module_builder.context, llvm::APInt::getSignedMinValue(width)),
              temp_name("neg.overflow"))
        : builder.CreateICmpNE(operand, zero, temp_name("neg.overflow"));
    llvm::Value* wrapped = builder.CreateSub(
        zero, operand,
        mode == IntegerOverflowMode::Saturating ? temp_name("neg.wrapped")
                                               : result_name);
    switch (mode) {
    case IntegerOverflowMode::Checked:
        emit_defect_branch(
            overflow, module_builder.integer_overflow_function(), "neg.overflow");
        return {wrapped, nullptr};
    case IntegerOverflowMode::Wrapping:
    case IntegerOverflowMode::Maybe:
        return {wrapped, mode == IntegerOverflowMode::Maybe ? overflow : nullptr};
    case IntegerOverflowMode::Saturating: {
        // MIN saturates to MAX; unsigned nonzero saturates to 0.
        llvm::Value* clamp = is_signed
            ? llvm::ConstantInt::get(
                  module_builder.context, llvm::APInt::getSignedMaxValue(width))
            : zero;
        return {builder.CreateSelect(overflow, clamp, wrapped, result_name),
                nullptr};
    }
    }
    return {wrapped, nullptr};
}

void FunctionBuilder::build_call(const LirCallInst& call) {
    if (call.kind == LirCallKind::Builtin) {
        build_builtin(call);
        return;
    }
    if (call.kind == LirCallKind::External) {
        build_external_call(call);
        return;
    }
    if (call.kind == LirCallKind::Runtime) {
        const LirValue& arg = call.args.front();
        const std::string printed =
            strip_direct_ref(effective_value_type(arg));
        llvm::Function* callee =
            module_builder.runtime_print_function(call.callee, printed);
        llvm::Value* argument = runtime_print_uses_pointer(printed)
            ? materialize_address(arg, arg.type)
            : materialize_for(arg, printed);
        llvm::CallInst* runtime_call = builder.CreateCall(callee, {argument});
        if (runtime_print_is_signext(printed)) {
            runtime_call->addParamAttr(0, llvm::Attribute::SExt);
        }
        if (runtime_print_is_zeroext(printed)) {
            runtime_call->addParamAttr(0, llvm::Attribute::ZExt);
        }
        return;
    }
    const LirFunction* callee_decl =
        resolve_direct_callee(module_builder.program, call.callee, call.calleeSymbol);
    llvm::Function* callee =
        module_builder.functions_by_symbol.at(callee_decl->linkage.symbol);
    std::vector<llvm::Value*> arguments;
    llvm::Value* result_slot = nullptr;
    if (callee_decl->returnPassKind == AbiPassKind::Indirect) {
        result_slot = create_entry_alloca(
            abi_type(callee_decl->returnType),
            type_info(callee_decl->returnType).align_bytes, temp_name("call.ret.addr"));
        arguments.push_back(result_slot);
    }
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        const LirParam& param = callee_decl->params[i];
        arguments.push_back(param_is_address(module_builder.program, param)
                                ? materialize_address(call.args[i], call.args[i].type)
                                : materialize_for(call.args[i], param.type));
    }
    const std::string return_type = normalize_direct_type(callee_decl->returnType);
    if (result_slot != nullptr) {
        builder.CreateCall(callee, arguments);
        if (call.result.has_value()) {
            addresses_by_identity[*call.result] = result_slot;
            values_by_identity.erase(*call.result);
        }
    } else if (call.result.has_value() && return_type != "Unit") {
        llvm::Value* result = builder.CreateCall(
            callee, arguments, sanitize_local_name(*call.result));
        if (direct_ref_inline_is_address(
                module_builder.program, return_type)) {
            // A view return carries the owner's address:
            // the result identity is that address, so a
            // value use loads the pointee and an address
            // use reaches the owner itself.
            addresses_by_identity[*call.result] = result;
            values_by_identity.erase(*call.result);
        } else {
            values_by_identity[*call.result] = result;
            addresses_by_identity.erase(*call.result);
        }
    } else {
        builder.CreateCall(callee, arguments);
    }
}

void FunctionBuilder::build_binary(const LirBinaryInst& binary) {
    // Compound assignment through a ref mut view types the binary as
    // the view type; operands materialize dereferenced to the inner.
    const std::string result_type =
        strip_direct_ref(normalize_direct_type(binary.type));
    const std::string result_name = sanitize_local_name(binary.result);
    if (binary.op == "range_exclusive" || binary.op == "range_inclusive") {
        const DirectTypeInfo range = type_info(result_type);
        llvm::Value* left = materialize_for(binary.left, range.element_type);
        llvm::Value* right = materialize_for(binary.right, range.element_type);
        llvm::Value* with_start = builder.CreateInsertValue(
            llvm::Constant::getNullValue(abi_type(result_type)), left, {0},
            temp_name("range.start"));
        llvm::Value* with_end =
            builder.CreateInsertValue(with_start, right, {1}, temp_name("range.end"));
        values_by_identity[binary.result] = builder.CreateInsertValue(
            with_end, builder.getInt1(binary.op == "range_inclusive"), {2}, result_name);
        addresses_by_identity.erase(binary.result);
        return;
    }
    if (binary.op == "in") {
        const DirectTypeInfo range = type_info(binary.right.type);
        llvm::Value* value = materialize_for(binary.left, range.element_type);
        llvm::Value* range_value = materialize_value(binary.right, binary.right.type);
        llvm::Value* start =
            builder.CreateExtractValue(range_value, {0}, temp_name("range.start"));
        llvm::Value* end = builder.CreateExtractValue(range_value, {1}, temp_name("range.end"));
        llvm::Value* inclusive =
            builder.CreateExtractValue(range_value, {2}, temp_name("range.inclusive"));
        // Char compares signed in the emitter (values stay below 2^21).
        const bool is_unsigned = is_unsigned_direct_integer_type(range.element_type);
        llvm::Value* above_start = is_unsigned
            ? builder.CreateICmpUGE(value, start, temp_name("range.above.start"))
            : builder.CreateICmpSGE(value, start, temp_name("range.above.start"));
        llvm::Value* below_exclusive = is_unsigned
            ? builder.CreateICmpULT(value, end, temp_name("range.below.exclusive.end"))
            : builder.CreateICmpSLT(value, end, temp_name("range.below.exclusive.end"));
        llvm::Value* below_inclusive = is_unsigned
            ? builder.CreateICmpULE(value, end, temp_name("range.below.inclusive.end"))
            : builder.CreateICmpSLE(value, end, temp_name("range.below.inclusive.end"));
        llvm::Value* below_end = builder.CreateSelect(
            inclusive, below_inclusive, below_exclusive, temp_name("range.below.end"));
        values_by_identity[binary.result] =
            builder.CreateAnd(above_start, below_end, result_name);
        addresses_by_identity.erase(binary.result);
        return;
    }
    const bool is_comparison = result_type == "Bool" &&
        (binary.op == "eq" || binary.op == "neq" || binary.op == "lt" ||
         binary.op == "lte" || binary.op == "gt" || binary.op == "gte");
    std::string operand_type = result_type;
    if (is_comparison) {
        operand_type.clear();
        for (const LirValue* side : {&binary.left, &binary.right}) {
            if (side->type != "integer literal" && side->type != "float literal" &&
                is_admitted_direct_type(module_builder.program, side->type) &&
                operand_type.empty()) {
                operand_type = strip_direct_ref(normalize_direct_type(side->type));
            }
        }
        if (operand_type.empty()) {
            operand_type = (binary.left.type == "float literal" ||
                            binary.right.type == "float literal")
                ? "Float64"
                : "Int32";
        }
    }
    if (is_comparison && (binary.op == "eq" || binary.op == "neq") &&
        operand_type == "Unit") {
        // Unit has one value, so equality is constant; there is no
        // payload to materialize (PRD section 22 point 12).
        values_by_identity[binary.result] =
            binary.op == "eq" ? builder.getTrue() : builder.getFalse();
        addresses_by_identity.erase(binary.result);
        return;
    }
    llvm::Value* left = materialize_for(binary.left, operand_type);
    llvm::Value* right = materialize_for(binary.right, operand_type);
    llvm::Value* result = nullptr;

    if (operand_type == "Str" && (binary.op == "eq" || binary.op == "neq")) {
        llvm::Value* left_address =
            create_entry_alloca(module_builder.slice_type, 8, temp_name("str.eq.left.addr"));
        store_to(left_address, "Str", left);
        llvm::Value* right_address =
            create_entry_alloca(module_builder.slice_type, 8, temp_name("str.eq.right.addr"));
        store_to(right_address, "Str", right);
        llvm::Value* equal = builder.CreateCall(
            module_builder.str_eq_function(), {left_address, right_address},
            binary.op == "eq" ? result_name : temp_name("str.eq.raw"));
        result = binary.op == "eq"
            ? equal
            : builder.CreateXor(equal, builder.getTrue(), result_name);
        values_by_identity[binary.result] = result;
        addresses_by_identity.erase(binary.result);
        return;
    }

    if (is_comparison && (binary.op == "eq" || binary.op == "neq") &&
        type_info(operand_type).kind == DirectTypeKind::Id) {
        // Id identity is (index, generation, tag) fieldwise; ids from
        // different arenas or across a reset are never equal.
        llvm::Value* equal = builder.getTrue();
        for (unsigned field = 0; field < 3; ++field) {
            llvm::Value* left_field = builder.CreateExtractValue(
                left, {field}, temp_name("id.eq.left"));
            llvm::Value* right_field = builder.CreateExtractValue(
                right, {field}, temp_name("id.eq.right"));
            equal = builder.CreateAnd(
                equal,
                builder.CreateICmpEQ(left_field, right_field, temp_name("id.eq.field")),
                temp_name("id.eq"));
        }
        result = binary.op == "eq"
            ? equal
            : builder.CreateXor(equal, builder.getTrue(), result_name);
        values_by_identity[binary.result] = result;
        addresses_by_identity.erase(binary.result);
        return;
    }

    if ((binary.op == "add" || binary.op == "sub" || binary.op == "mul" ||
         binary.op == "div" || binary.op == "rem") &&
        (is_signed_direct_integer_type(operand_type) ||
         is_unsigned_direct_integer_type(operand_type))) {
        // Checked in every mode (PRD section 22 point 13); compound
        // assignment lowers through this same binary path.
        const IntegerArithmeticResult checked = emit_integer_arithmetic(
            binary.op, operand_type, left, right,
            binary.overflow == OverflowCheck::None
                ? IntegerOverflowMode::Wrapping
                : IntegerOverflowMode::Checked,
            result_name);
        values_by_identity[binary.result] = checked.value;
        addresses_by_identity.erase(binary.result);
        return;
    }

    llvm::Value* arithmetic_right = right;
    llvm::Value* signed_overflow = nullptr;
    std::string operation_name = result_name;
    if ((binary.op == "div" || binary.op == "rem") &&
        !is_direct_floating_type(operand_type)) {
        // Guard exactly like the text emitter: zero divisor defects,
        // MIN / -1 selects the wrapping result, neither reaches sdiv.
        llvm::Type* type = llvm_type(operand_type);
        const unsigned width = direct_integer_bit_width(operand_type);
        llvm::Value* zero = llvm::ConstantInt::get(type, 0);
        llvm::Value* is_zero = builder.CreateICmpEQ(right, zero, temp_name("div.zero"));
        llvm::Value* invalid_divisor = is_zero;
        if (is_signed_direct_integer_type(operand_type)) {
            llvm::APInt minimum = llvm::APInt::getSignedMinValue(width);
            llvm::Value* is_min = builder.CreateICmpEQ(
                left, llvm::ConstantInt::get(module_builder.context, minimum),
                temp_name("div.is.min"));
            llvm::Value* is_minus_one = builder.CreateICmpEQ(
                right,
                llvm::ConstantInt::get(module_builder.context, llvm::APInt::getAllOnes(width)),
                temp_name("div.is.minus.one"));
            signed_overflow =
                builder.CreateAnd(is_min, is_minus_one, temp_name("div.overflow"));
            invalid_divisor =
                builder.CreateOr(is_zero, signed_overflow, temp_name("div.invalid"));
            operation_name = temp_name("div.result");
        }
        arithmetic_right = builder.CreateSelect(
            invalid_divisor, llvm::ConstantInt::get(type, 1), right,
            temp_name("div.safe.divisor"));
        llvm::BasicBlock* fail_block = inline_block("div.zero");
        llvm::BasicBlock* ok_block = inline_block("div.ok");
        builder.CreateCondBr(is_zero, fail_block, ok_block);
        builder.SetInsertPoint(fail_block);
        llvm::CallInst* defect_call =
            builder.CreateCall(module_builder.division_by_zero_function(), {});
        defect_call->setDoesNotReturn();
        builder.CreateUnreachable();
        builder.SetInsertPoint(ok_block);
    }

    if (binary.op == "shift_left" || binary.op == "shift_right") {
        // Overshift is a defect in every mode (ratified design decision, 2026-12-19):
        // a negative count or a count at or beyond the type width
        // never reaches the LLVM shift, exactly like the div guard.
        llvm::Type* type = llvm_type(operand_type);
        const unsigned width = direct_integer_bit_width(operand_type);
        llvm::Value* width_value =
            llvm::ConstantInt::get(type, width);
        llvm::Value* too_large = builder.CreateICmpUGE(
            right, width_value, temp_name("shift.too.large"));
        llvm::Value* invalid = too_large;
        if (is_signed_direct_integer_type(operand_type)) {
            llvm::Value* negative = builder.CreateICmpSLT(
                right, llvm::ConstantInt::get(type, 0),
                temp_name("shift.negative"));
            invalid = builder.CreateOr(
                too_large, negative, temp_name("shift.invalid"));
        }
        arithmetic_right = builder.CreateSelect(
            invalid, llvm::ConstantInt::get(type, 0), right,
            temp_name("shift.safe.count"));
        llvm::BasicBlock* fail_block = inline_block("shift.range");
        llvm::BasicBlock* ok_block = inline_block("shift.ok");
        builder.CreateCondBr(invalid, fail_block, ok_block);
        builder.SetInsertPoint(fail_block);
        llvm::CallInst* defect_call =
            builder.CreateCall(module_builder.shift_out_of_range_function(), {});
        defect_call->setDoesNotReturn();
        builder.CreateUnreachable();
        builder.SetInsertPoint(ok_block);
        if (binary.op == "shift_left" && binary.overflow != OverflowCheck::None) {
            // Shift-left overflow is a defect in every mode (PRD
            // section 22 point 13): the mathematical result must fit
            // the type, so discarding a nonzero bit (unsigned) or
            // crossing the sign boundary (signed) never wraps
            // silently. Shifting back by the same count must recover
            // the operand exactly; an exact boundary result such as
            // -1 << 31 == MIN or 1 << 30 stays valid, and a zero
            // count always recovers the operand. Compound `<<=`
            // lowers through this same binary path.
            llvm::Value* shifted = builder.CreateShl(
                left, arithmetic_right, temp_name("shift.left.checked"));
            llvm::Value* recovered =
                is_signed_direct_integer_type(operand_type)
                    ? builder.CreateAShr(
                          shifted, arithmetic_right,
                          temp_name("shift.left.recovered"))
                    : builder.CreateLShr(
                          shifted, arithmetic_right,
                          temp_name("shift.left.recovered"));
            llvm::Value* overflow = builder.CreateICmpNE(
                recovered, left, temp_name("shift.left.overflow"));
            emit_defect_branch(
                overflow, module_builder.integer_overflow_function(),
                "shift.left.overflow");
        }
    }

    if (binary.op == "add") {
        result = is_direct_floating_type(operand_type)
            ? builder.CreateFAdd(left, arithmetic_right, operation_name)
            : builder.CreateAdd(left, arithmetic_right, operation_name);
    } else if (binary.op == "sub") {
        result = is_direct_floating_type(operand_type)
            ? builder.CreateFSub(left, arithmetic_right, operation_name)
            : builder.CreateSub(left, arithmetic_right, operation_name);
    } else if (binary.op == "mul") {
        result = is_direct_floating_type(operand_type)
            ? builder.CreateFMul(left, arithmetic_right, operation_name)
            : builder.CreateMul(left, arithmetic_right, operation_name);
    } else if (binary.op == "div") {
        if (is_direct_floating_type(operand_type)) {
            result = builder.CreateFDiv(left, arithmetic_right, operation_name);
        } else if (is_signed_direct_integer_type(operand_type)) {
            result = builder.CreateSDiv(left, arithmetic_right, operation_name);
        } else {
            result = builder.CreateUDiv(left, arithmetic_right, operation_name);
        }
    } else if (binary.op == "bit_and") {
        result = builder.CreateAnd(left, arithmetic_right, operation_name);
    } else if (binary.op == "bit_or") {
        result = builder.CreateOr(left, arithmetic_right, operation_name);
    } else if (binary.op == "bit_xor") {
        result = builder.CreateXor(left, arithmetic_right, operation_name);
    } else if (binary.op == "shift_left") {
        result = builder.CreateShl(left, arithmetic_right, operation_name);
    } else if (binary.op == "shift_right") {
        // Arithmetic on signed types, logical on unsigned types.
        result = is_signed_direct_integer_type(operand_type)
            ? builder.CreateAShr(left, arithmetic_right, operation_name)
            : builder.CreateLShr(left, arithmetic_right, operation_name);
    } else if (binary.op == "rem") {
        result = is_signed_direct_integer_type(operand_type)
            ? builder.CreateSRem(left, arithmetic_right, operation_name)
            : builder.CreateURem(left, arithmetic_right, operation_name);
    } else if (is_direct_floating_type(operand_type)) {
        const llvm::CmpInst::Predicate predicate =
            binary.op == "eq" ? llvm::CmpInst::FCMP_OEQ
            : binary.op == "neq" ? llvm::CmpInst::FCMP_UNE
            : binary.op == "lt" ? llvm::CmpInst::FCMP_OLT
            : binary.op == "lte" ? llvm::CmpInst::FCMP_OLE
            : binary.op == "gt" ? llvm::CmpInst::FCMP_OGT
                                 : llvm::CmpInst::FCMP_OGE;
        result = builder.CreateFCmp(predicate, left, arithmetic_right, operation_name);
    } else {
        const bool is_signed = is_signed_direct_integer_type(operand_type);
        const llvm::CmpInst::Predicate predicate =
            binary.op == "eq" ? llvm::CmpInst::ICMP_EQ
            : binary.op == "neq" ? llvm::CmpInst::ICMP_NE
            : binary.op == "lt" ? (is_signed ? llvm::CmpInst::ICMP_SLT : llvm::CmpInst::ICMP_ULT)
            : binary.op == "lte" ? (is_signed ? llvm::CmpInst::ICMP_SLE : llvm::CmpInst::ICMP_ULE)
            : binary.op == "gt" ? (is_signed ? llvm::CmpInst::ICMP_SGT : llvm::CmpInst::ICMP_UGT)
                                 : (is_signed ? llvm::CmpInst::ICMP_SGE : llvm::CmpInst::ICMP_UGE);
        result = builder.CreateICmp(predicate, left, arithmetic_right, operation_name);
    }
    if (signed_overflow != nullptr) {
        const unsigned width = direct_integer_bit_width(operand_type);
        llvm::Value* wrapped = binary.op == "div"
            ? llvm::ConstantInt::get(
                  module_builder.context, llvm::APInt::getSignedMinValue(width))
            : llvm::ConstantInt::get(llvm_type(operand_type), 0);
        result = builder.CreateSelect(signed_overflow, wrapped, result, result_name);
    }
    values_by_identity[binary.result] = result;
    addresses_by_identity.erase(binary.result);
}

void FunctionBuilder::build() {
    llvm_function = module_builder.functions_by_symbol.at(function.linkage.symbol);
    std::vector<llvm::BasicBlock*> ordered_blocks;
    for (const LirBlock& block : function.blocks) {
        auto* llvm_block = llvm::BasicBlock::Create(
            module_builder.context, sanitize_block_label(block.label), llvm_function);
        blocks_by_label[block.label] = llvm_block;
        ordered_blocks.push_back(llvm_block);
    }

    // Payload bindings materialize at their target block start, exactly
    // where the emitter runs its pending choice bindings.
    for (const LirBlock& block : function.blocks) {
        for (const LirInst& inst : block.insts) {
            if (const auto* switch_inst = std::get_if<LirSwitchInst>(&inst)) {
                for (const LirSwitchCase& item : switch_inst->cases) {
                    if (item.tag != "_" && !item.bindings.empty()) {
                        pending_bindings[item.targetLabel].push_back(PendingBinding{
                            switch_inst->value, item.tag, item.bindings, item.bindingKeys,
                            item.bindingBorrowed});
                    }
                }
            } else if (const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                pending_iter_bindings[iter->bodyLabel].push_back(PendingIterBinding{
                    iter->iterable, iter->itemName, iter->indexName, iter->itemType,
                    block.label + "::" + iter->itemName, iter->itemBindingKey,
                    iter->indexBindingKey});
            } else if (const auto* try_inst = std::get_if<LirTryInst>(&inst)) {
                if (!try_inst->successLabel.empty()) {
                    pending_bindings[try_inst->successLabel].push_back(PendingBinding{
                        try_inst->value, "Ok", {try_inst->okName}, {try_inst->okBindingKey}});
                }
                pending_bindings[try_inst->failLabel].push_back(PendingBinding{
                    try_inst->value, "Fail", {try_inst->failName}, {try_inst->failBindingKey}});
            }
        }
    }

    std::size_t param_index = 0;
    if (function.returnPassKind == AbiPassKind::Indirect) {
        return_slot = llvm_function->getArg(param_index++);
        return_slot->setName("ret.slot");
    }
    for (const LirParam& param : function.params) {
        llvm::Argument* argument = llvm_function->getArg(param_index++);
        const std::string identity = binding_identity(param.bindingKey, param.name);
        if (param_is_address(module_builder.program, param)) {
            argument->setName(sanitize_local_name("arg." + param.name + ".addr"));
            addresses_by_identity[identity] = argument;
        } else {
            argument->setName(sanitize_local_name("arg." + param.name));
            values_by_identity[identity] = argument;
        }
    }

    // Object storage lives in the entry block in encounter order; the
    // stores that initialize it stay at their original locations below.
    for (const LirBlock& block : function.blocks) {
        for (const LirInst& inst : block.insts) {
            const auto* object = std::get_if<LirObjectInst>(&inst);
            if (object == nullptr) {
                continue;
            }
            const std::string normalized_type = normalize_direct_type(object->type);
            std::string pointer_name = sanitize_local_name(object->name + ".addr");
            if (!allocated_local_names.insert(pointer_name).second) {
                do {
                    pointer_name = temp_name(object->name + ".addr");
                } while (!allocated_local_names.insert(pointer_name).second);
            }
            const std::string identity = binding_identity(object->bindingKey, object->name);
            object_types_by_identity[identity] = normalized_type;
            if (is_borrow_pointer_object_type(module_builder.program, normalized_type)) {
                borrow_pointer_objects.insert(identity);
                stack_slots_by_identity[identity] = create_entry_alloca(
                    llvm::PointerType::getUnqual(module_builder.context), 8, pointer_name);
            } else {
                stack_slots_by_identity[identity] = create_entry_alloca(
                    abi_type(normalized_type),
                    type_info(strip_direct_ref(normalized_type)).align_bytes,
                    pointer_name);
            }
        }
    }

    // Iterator storage lives in the entry block, created before the body
    // so entry initialization precedes every scan site.
    for (const LirBlock& block : function.blocks) {
        for (const LirInst& inst : block.insts) {
            if (const auto* init = std::get_if<LirScanInitInst>(&inst)) {
                const std::string stripped =
                    strip_direct_ref(normalize_direct_type(init->iterable.type));
                ensure_iterator_state(
                    init->stateKey, init->itemName, init->indexName, init->itemType,
                    type_info(stripped).kind == DirectTypeKind::Range);
            } else if (const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                const std::string stripped =
                    strip_direct_ref(normalize_direct_type(iter->iterable.type));
                ensure_iterator_state(
                    block.label + "::" + iter->itemName, iter->itemName, iter->indexName,
                    iter->itemType, type_info(stripped).kind == DirectTypeKind::Range);
            }
        }
    }

    // Hidden drop flags for bindings that reach a conditional
    // drop (definite assignment, ratified design decision 2026-12-22). Every flag
    // starts false; an owned parameter arrives with a value, so
    // its flag starts true. Binding/assignment/move flag stores
    // in the instruction stream maintain the rest.
    for (const LirBlock& block : function.blocks) {
        for (const LirInst& inst : block.insts) {
            std::string identity;
            if (const auto* flag = std::get_if<LirDropFlagInst>(&inst)) {
                identity = binding_identity(flag->bindingKey, flag->name);
            } else if (const auto* drop = std::get_if<LirDropInst>(&inst);
                       drop && drop->conditional) {
                identity = binding_identity(drop->bindingKey, drop->name);
            }
            if (!identity.empty() &&
                !drop_flags_by_identity.contains(identity)) {
                drop_flags_by_identity[identity] = create_entry_alloca(
                    llvm::Type::getInt1Ty(module_builder.context), 1,
                    temp_name("drop.flag.addr"));
            }
        }
    }
    if (!drop_flags_by_identity.empty() && !ordered_blocks.empty()) {
        builder.SetInsertPoint(ordered_blocks.front());
        for (const auto& [identity, slot] : drop_flags_by_identity) {
            bool is_param = false;
            for (const LirParam& param : function.params) {
                if (binding_identity(param.bindingKey, param.name) == identity) {
                    is_param = true;
                }
            }
            llvm::StoreInst* store = builder.CreateStore(
                is_param ? builder.getTrue() : builder.getFalse(), slot);
            store->setAlignment(llvm::Align(1));
        }
    }

    const std::string return_type = normalize_direct_type(function.returnType);
    for (std::size_t block_index = 0; block_index < function.blocks.size(); ++block_index) {
        const LirBlock& block = function.blocks[block_index];
        next_original_block = block_index + 1 < ordered_blocks.size()
            ? ordered_blocks[block_index + 1]
            : nullptr;
        builder.SetInsertPoint(ordered_blocks[block_index]);
        if (const auto found = pending_iter_bindings.find(block.label);
            found != pending_iter_bindings.end()) {
            for (const PendingIterBinding& binding : found->second) {
                materialize_iter_binding(binding);
            }
        }
        if (const auto found = pending_bindings.find(block.label);
            found != pending_bindings.end()) {
            for (const PendingBinding& binding : found->second) {
                materialize_binding(binding);
            }
        }
        bool has_terminator = false;
        for (const LirInst& inst : block.insts) {
            if (const auto* object = std::get_if<LirObjectInst>(&inst)) {
                const std::string identity =
                    binding_identity(object->bindingKey, object->name);
                if (type_info(object->type).owned_drop) {
                    uninitialized_owned_aggregates.insert(identity);
                    initialized_fields.erase(identity);
                }
            } else if (std::holds_alternative<LirPhiInst>(inst)) {
                // Control phi carries no value, exactly as in the text IR.
            } else if (const auto* store = std::get_if<LirStoreInst>(&inst)) {
                const std::string identity =
                    binding_identity(store->targetBindingKey, store->target);
                if (store->throughBorrow) {
                    // Write the inner value through the borrow: a local
                    // borrow object holds the owner address in its ptr
                    // slot; an address parameter already is that address.
                    llvm::Value* owner_address = nullptr;
                    std::string view_type;
                    if (borrow_pointer_objects.contains(identity)) {
                        llvm::LoadInst* owner = builder.CreateLoad(
                            llvm::PointerType::getUnqual(module_builder.context),
                            stack_slots_by_identity.at(identity),
                            temp_name("borrow.ptr"));
                        owner->setAlignment(llvm::Align(8));
                        owner_address = owner;
                        view_type = object_types_by_identity.at(identity);
                    } else {
                        owner_address = addresses_by_identity.at(identity);
                        if (const auto found = object_types_by_identity.find(identity);
                            found != object_types_by_identity.end()) {
                            view_type = found->second;
                        }
                        for (const LirParam& param : function.params) {
                            if (binding_identity(param.bindingKey, param.name) ==
                                identity) {
                                view_type = normalize_direct_type(param.type);
                            }
                        }
                    }
                    const std::string inner_type = strip_direct_ref(view_type);
                    store_to(
                        owner_address, inner_type,
                        materialize_for(store->value, inner_type));
                    continue;
                }
                llvm::Value* slot = stack_slots_by_identity.at(identity);
                const std::string stored_type = object_types_by_identity.at(identity);
                if (borrow_pointer_objects.contains(identity)) {
                    // Store the owner's address, not an aggregate copy,
                    // so field stores through this borrow reach the
                    // owner (maturity K14).
                    llvm::Value* owner_address = materialize_address(
                        store->value, strip_direct_ref(stored_type));
                    store_to_align(slot, stored_type, 8, owner_address);
                } else {
                    store_to(slot, stored_type, materialize_for(store->value, stored_type));
                }
                uninitialized_owned_aggregates.erase(identity);
                initialized_fields.erase(identity);
            } else if (const auto* return_inst = std::get_if<LirReturnInst>(&inst)) {
                if (return_slot != nullptr) {
                    store_to(
                        return_slot, return_type,
                        materialize_for(return_inst->value, return_type));
                    builder.CreateRetVoid();
                } else if (return_type == "Unit") {
                    builder.CreateRetVoid();
                } else if (direct_ref_inline_is_address(
                               module_builder.program, return_type)) {
                    // Return the owner's address itself, never an
                    // element copy (see the signature ABI above).
                    builder.CreateRet(
                        materialize_address(return_inst->value, return_type));
                } else {
                    builder.CreateRet(materialize_for(return_inst->value, return_type));
                }
                has_terminator = true;
            } else if (const auto* discard = std::get_if<LirDiscardInst>(&inst)) {
                (void)materialize_value(discard->value, effective_value_type(discard->value));
            } else if (const auto* drop = std::get_if<LirDropInst>(&inst)) {
                build_drop(*drop);
            } else if (const auto* flag = std::get_if<LirDropFlagInst>(&inst)) {
                set_drop_flag(
                    binding_identity(flag->bindingKey, flag->name), flag->value);
            } else if (const auto* branch = std::get_if<LirBranchInst>(&inst)) {
                const std::string condition_type =
                    strip_direct_ref(effective_value_type(branch->condition));
                llvm::Value* condition =
                    materialize_for(branch->condition, condition_type);
                if (condition_type != "Bool") {
                    condition = builder.CreateICmpNE(
                        condition, llvm::ConstantInt::get(llvm_type(condition_type), 0),
                        temp_name("cond"));
                }
                builder.CreateCondBr(
                    condition, blocks_by_label.at(branch->trueLabel),
                    blocks_by_label.at(branch->falseLabel));
                has_terminator = true;
            } else if (const auto* go = std::get_if<LirGotoInst>(&inst)) {
                builder.CreateBr(blocks_by_label.at(go->targetLabel));
                has_terminator = true;
            } else if (const auto* break_inst = std::get_if<LirBreakInst>(&inst)) {
                builder.CreateBr(blocks_by_label.at(break_inst->targetLabel));
                has_terminator = true;
            } else if (const auto* continue_inst = std::get_if<LirContinueInst>(&inst)) {
                builder.CreateBr(blocks_by_label.at(continue_inst->targetLabel));
                has_terminator = true;
            } else if (const auto* call = std::get_if<LirCallInst>(&inst)) {
                build_call(*call);
            } else if (const auto* unary = std::get_if<LirUnaryInst>(&inst)) {
                const std::string result_type =
                    strip_direct_ref(normalize_direct_type(unary->type));
                const bool is_cast = unary->op.rfind("as:", 0) == 0;
                const std::string operand_type = unary->operand.type == "integer literal" ? "Int32"
                    : unary->operand.type == "float literal" ? "Float64"
                    : strip_direct_ref(normalize_direct_type(unary->operand.type));
                llvm::Value* operand = materialize_for(unary->operand, is_cast ? operand_type : result_type);
                llvm::Value* result = nullptr;
                if (is_cast) {
                    llvm::Type* target = llvm_type(result_type);
                    const bool src_float = is_direct_floating_type(operand_type);
                    const bool dst_float = is_direct_floating_type(result_type);
                    const bool src_signed = is_signed_direct_integer_type(operand_type);
                    const bool dst_signed = is_signed_direct_integer_type(result_type);
                    const std::string name = sanitize_local_name(unary->result);
                    if (src_float && dst_float) result = builder.CreateFPCast(operand, target, name);
                    else if (src_float) {
                        // Saturating cast: out-of-range clamps, NaN -> 0.
                        llvm::Function* sat = llvm::Intrinsic::getOrInsertDeclaration(
                            module_builder.module.get(),
                            dst_signed ? llvm::Intrinsic::fptosi_sat : llvm::Intrinsic::fptoui_sat,
                            {target, operand->getType()});
                        result = builder.CreateCall(sat, {operand}, name);
                    }
                    else if (dst_float) result = src_signed ? builder.CreateSIToFP(operand, target, name) : builder.CreateUIToFP(operand, target, name);
                    else if ((is_signed_direct_integer_type(operand_type) ||
                              is_unsigned_direct_integer_type(operand_type) ||
                              operand_type == "Char") &&
                             (is_signed_direct_integer_type(result_type) ||
                              is_unsigned_direct_integer_type(result_type))) {
                        // Integer `as` is checked in every mode (PRD
                        // section 22 point 13): a value outside the
                        // target range defects instead of truncating
                        // or flipping sign. Provably-fitting widening
                        // casts skip the check entirely.
                        // Char is an unsigned 32-bit scalar value.
                        const unsigned src_width = operand_type == "Char"
                            ? 32
                            : direct_integer_bit_width(operand_type);
                        const unsigned dst_width =
                            direct_integer_bit_width(result_type);
                        const bool provably_fits =
                            unary->overflow == OverflowCheck::None ||
                            (src_signed && dst_signed && dst_width >= src_width) ||
                            (!src_signed && !dst_signed && dst_width >= src_width) ||
                            (!src_signed && dst_signed && dst_width > src_width);
                        if (provably_fits) {
                            result = builder.CreateIntCast(
                                operand, target, src_signed, name);
                        } else if (dst_width < src_width) {
                            // Roundtrip: narrowing (any sign mix) fits
                            // exactly when extending the truncated
                            // value back reproduces the operand.
                            llvm::Value* truncated = builder.CreateIntCast(
                                operand, target, src_signed, name);
                            llvm::Value* roundtrip = builder.CreateIntCast(
                                truncated, operand->getType(), dst_signed,
                                temp_name("cast.roundtrip"));
                            llvm::Value* out_of_range = builder.CreateICmpNE(
                                roundtrip, operand, temp_name("cast.overflow"));
                            emit_defect_branch(
                                out_of_range,
                                module_builder.integer_overflow_function(),
                                "cast.overflow");
                            result = truncated;
                        } else {
                            // Signed -> unsigned (equal or wider) and
                            // unsigned -> signed (equal width): only
                            // the sign bit can fall outside the range.
                            llvm::Value* out_of_range = builder.CreateICmpSLT(
                                operand,
                                llvm::ConstantInt::get(operand->getType(), 0),
                                temp_name("cast.overflow"));
                            emit_defect_branch(
                                out_of_range,
                                module_builder.integer_overflow_function(),
                                "cast.overflow");
                            result = builder.CreateIntCast(
                                operand, target, src_signed, name);
                        }
                    }
                    else result = builder.CreateIntCast(operand, target, src_signed, name);
                } else if (unary->op == "-") {
                    if (is_direct_floating_type(result_type)) {
                        result = builder.CreateFNeg(
                            operand, sanitize_local_name(unary->result));
                    } else if (is_signed_direct_integer_type(result_type) ||
                               is_unsigned_direct_integer_type(result_type)) {
                        // Literal trap: -128_Int8 materializes the
                        // operand 128 truncated to MIN before negation;
                        // the negated literal itself is exactly MIN
                        // and must not defect. A magnitude that fits
                        // negated but not positive is 2^(width-1).
                        const auto literal =
                            parse_integer_literal_value(unary->operand.text);
                        const bool minimum_literal =
                            literal.has_value() && !literal->negative &&
                            is_signed_direct_integer_type(result_type) &&
                            integer_literal_fits_type(
                                IntegerLiteralValue{true, literal->magnitude},
                                result_type) &&
                            !integer_literal_fits_type(*literal, result_type);
                        result = minimum_literal
                            ? llvm::ConstantInt::get(
                                  module_builder.context,
                                  llvm::APInt::getSignedMinValue(
                                      direct_integer_bit_width(result_type)))
                            : emit_integer_negation(
                                  result_type, operand,
                                  unary->overflow == OverflowCheck::None
                                      ? IntegerOverflowMode::Wrapping
                                      : IntegerOverflowMode::Checked,
                                  sanitize_local_name(unary->result))
                                  .value;
                    } else {
                        result = builder.CreateSub(
                            llvm::ConstantInt::get(llvm_type(result_type), 0),
                            operand, sanitize_local_name(unary->result));
                    }
                } else if (unary->op == "~") {
                    result = builder.CreateXor(
                        operand,
                        llvm::ConstantInt::getAllOnesValue(llvm_type(result_type)),
                        sanitize_local_name(unary->result));
                } else {
                    result = builder.CreateXor(
                        operand, builder.getTrue(), sanitize_local_name(unary->result));
                }
                values_by_identity[unary->result] = result;
                addresses_by_identity.erase(unary->result);
            } else if (const auto* binary = std::get_if<LirBinaryInst>(&inst)) {
                build_binary(*binary);
            } else if (const auto* field = std::get_if<LirFieldInst>(&inst)) {
                build_field(*field);
            } else if (const auto* store_field = std::get_if<LirStoreFieldInst>(&inst)) {
                build_store_field(*store_field);
            } else if (const auto* make = std::get_if<LirChoiceMakeInst>(&inst)) {
                build_choice_make(*make);
            } else if (const auto* switch_inst = std::get_if<LirSwitchInst>(&inst)) {
                build_switch(*switch_inst);
                has_terminator = true;
            } else if (const auto* try_inst = std::get_if<LirTryInst>(&inst)) {
                has_terminator = build_try(*try_inst);
            } else if (const auto* view = std::get_if<LirStrRangeViewInst>(&inst)) {
                build_str_range_view(*view);
            } else if (const auto* init = std::get_if<LirScanInitInst>(&inst)) {
                build_scan_init(*init);
            } else if (const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                build_iter_next(*iter, block.label);
                has_terminator = true;
            } else if (const auto* index = std::get_if<LirIndexInst>(&inst)) {
                build_index(*index);
            } else if (const auto* store_index = std::get_if<LirStoreIndexInst>(&inst)) {
                build_store_index(*store_index);
            } else if (const auto* bounds = std::get_if<LirBoundsCheckInst>(&inst)) {
                build_bounds_check(*bounds);
            } else if (const auto* defect = std::get_if<LirDefectInst>(&inst)) {
                // Named defect, never a silent trap: a bounds check
                // stashes its index/range and length values under
                // this fail label (build_bounds_check), and the
                // runtime defect function prints the fatal message
                // and aborts, like integer overflow.
                if (const auto found = defect_calls_by_label.find(block.label);
                    found != defect_calls_by_label.end()) {
                    emit_defect_call(found->second.function, found->second.args);
                } else if (defect->kind == "unreachable_choice") {
                    emit_defect_call(
                        module_builder.unreachable_choice_function(), {});
                } else {
                    emit_defect_call(
                        module_builder.generic_bounds_defect_function(), {});
                }
                has_terminator = true;
            } else {
                throw std::runtime_error(
                    "internal compiler error: unsupported instruction reached native code generation in function '" +
                    function.name + "'.");
            }
        }
        if (!has_terminator) {
            // Fallthrough rule replicated from the text emitter.
            // A defect block is never a fallthrough target: its
            // predecessor edge is the bounds check's fail edge
            // inside this block, not the block's own exit, so a
            // void body ending in a bounded span/replace store
            // (`view[0] = 9` after `ints.span(0, ints.len())`)
            // branched into the span defect and aborted on the
            // success path (integrasi52 audit).
            const bool next_is_defect =
                block_index + 1 < function.blocks.size() &&
                !function.blocks[block_index + 1].insts.empty() &&
                std::holds_alternative<LirDefectInst>(
                    function.blocks[block_index + 1].insts.front());
            const bool next_accepts_fallthrough =
                !next_is_defect &&
                block_index + 1 < function.blocks.size() &&
                std::find(
                    function.blocks[block_index + 1].predecessors.begin(),
                    function.blocks[block_index + 1].predecessors.end(), block.label) !=
                    function.blocks[block_index + 1].predecessors.end();
            if (next_accepts_fallthrough) {
                builder.CreateBr(ordered_blocks[block_index + 1]);
            } else if (return_type == "Unit" || return_slot != nullptr) {
                builder.CreateRetVoid();
            } else {
                builder.CreateUnreachable();
            }
        }
    }
}

std::unique_ptr<llvm::Module> build_direct_module(
    const DirectProgram& program, llvm::LLVMContext& context, bool release) {
    ModuleBuilder module_builder{program, context};
    module_builder.release = release;
    module_builder.module = std::make_unique<llvm::Module>("claw", context);
    module_builder.module->setTargetTriple(llvm::Triple(std::string(nativeTargetTriple())));
    auto* pointer_type = llvm::PointerType::getUnqual(context);
    module_builder.slice_type = llvm::StructType::create(
        context, {pointer_type, llvm::Type::getInt64Ty(context)}, "claw.slice");
    module_builder.buffer_type = llvm::StructType::create(
        context,
        {pointer_type, llvm::Type::getInt64Ty(context), llvm::Type::getInt64Ty(context)},
        "claw.buffer");
    module_builder.hashed_buffer_type = llvm::StructType::create(
        context,
        {pointer_type, llvm::Type::getInt64Ty(context),
         llvm::Type::getInt64Ty(context), llvm::Type::getInt64Ty(context),
         llvm::Type::getInt64Ty(context)},
        "claw.hashed_buffer");
    module_builder.queue_buffer_type = llvm::StructType::create(
        context,
        {pointer_type, llvm::Type::getInt64Ty(context),
         llvm::Type::getInt64Ty(context), llvm::Type::getInt64Ty(context)},
        "claw.queue_buffer");

    // Static string bytes intern before function string literals, matching
    // the text emitter's global numbering order. Static values carry the
    // same quoted-literal representation as string expressions; decode
    // escapes and intern by decoded bytes so keys can never collide
    // across different byte contents.
    for (const LirStatic* static_decl : program.statics) {
        if (normalize_direct_type(static_decl->type) == "Str") {
            const std::string decoded =
                decode_string_literal_text(static_decl->value).value_or("");
            module_builder.intern_string(decoded, decoded);
        }
    }
    for (const LirStatic* static_decl : program.statics) {
        const std::string normalized_type = normalize_direct_type(static_decl->type);
        llvm::Constant* initializer = nullptr;
        if (is_direct_integer_type(normalized_type) || normalized_type == "Char") {
            initializer = integer_constant(
                context, parse_integer_literal_value(static_decl->value).value(),
                direct_integer_bit_width(normalized_type));
        } else if (normalized_type == "Unit") {
            initializer = llvm::Constant::getNullValue(
                module_builder.llvm_type(normalized_type));
        } else if (normalized_type == "Bool") {
            initializer = llvm::ConstantInt::getBool(context, static_decl->value == "true");
        } else if (normalized_type == "Float32" || normalized_type == "Float64") {
            initializer = float_constant(context, static_decl->value, normalized_type);
        } else {
            const std::string decoded =
                decode_string_literal_text(static_decl->value).value_or("");
            llvm::GlobalVariable* bytes =
                module_builder.intern_string(decoded, decoded);
            initializer = llvm::ConstantStruct::get(
                module_builder.slice_type,
                {bytes, llvm::ConstantInt::get(
                            llvm::Type::getInt64Ty(context), decoded.size())});
        }
        const bool is_pool_static = normalized_type.starts_with("Pool[");
        if (is_pool_static) {
            // Static Pool[T, N]: mutable zeroed inline storage at
            // a fixed address, no heap. take() mints the identity
            // tag and sets generation/len on its one claim; the
            // payload needs no drop (sema), so nothing is ever
            // dropped at program exit.
            initializer = llvm::ConstantAggregateZero::get(
                module_builder.llvm_type(normalized_type));
        }
        auto* global = new llvm::GlobalVariable(
            *module_builder.module, module_builder.llvm_type(normalized_type),
            !is_pool_static,
            linkage_of(static_decl->link.linkage), initializer, static_decl->link.symbol);
        if (is_pool_static) {
            global->setAlignment(llvm::Align(
                module_builder.type_info(normalized_type).align_bytes));
            auto* taken = new llvm::GlobalVariable(
                *module_builder.module, llvm::Type::getInt8Ty(context), false,
                llvm::GlobalValue::InternalLinkage,
                llvm::ConstantInt::get(context, llvm::APInt(8, 0)),
                static_decl->link.symbol + ".taken");
            taken->setAlignment(llvm::Align(1));
            module_builder.static_taken_by_symbol[static_decl->link.symbol] = taken;
        }
        module_builder.statics_by_symbol[static_decl->link.symbol] = global;
    }

    for (const LirFunction* function : program.functions) {
        std::vector<llvm::Type*> param_types;
        if (function->returnPassKind == AbiPassKind::Indirect) {
            param_types.push_back(pointer_type);
        }
        for (const LirParam& param : function->params) {
            param_types.push_back(param_is_address(program, param)
                                      ? pointer_type
                                      : module_builder.abi_type(param.type));
        }
        // A Unit return is void at the signature; the stored
        // [0 x i8] form is only for Unit values in storage. A
        // `ref Array[T, N]` return is the owner's address (one
        // pointer), like a `ref Array` parameter: Array is inline
        // storage, so returning the aggregate would detach the
        // view from the owner and share owned elements with it.
        llvm::Type* return_type =
            function->returnPassKind == AbiPassKind::Indirect ||
                    normalize_direct_type(function->returnType) == "Unit"
                ? llvm::Type::getVoidTy(context)
                : direct_ref_inline_is_address(program, function->returnType)
                    ? pointer_type
                    : module_builder.abi_type(function->returnType);
        auto* function_type = llvm::FunctionType::get(return_type, param_types, false);
        auto* llvm_function = llvm::Function::Create(
            function_type, linkage_of(function->linkage.linkage), function->linkage.symbol,
            module_builder.module.get());
        module_builder.functions_by_symbol[function->linkage.symbol] = llvm_function;
    }
    module_builder.prepare_closures();
    for (const LirFunction* function : program.functions) {
        FunctionBuilder function_builder(module_builder, *function);
        function_builder.build();
    }
    module_builder.build_closure_functions();
    module_builder.build_drop_functions();
    module_builder.build_show_functions();

    if (program.entry_function == nullptr) {
        // Library inspection (`claw llvm` without `fn main`): the
        // admitted functions only, no native entry wrapper.
        return std::move(module_builder.module);
    }
    // Native entry wrapper. The C argc/argv pair is captured
    // into the runtime process boundary (i67) before any user
    // code, so std.process can copy argument bytes out through
    // scalar-length helpers; no pointer reaches Cat itself.
    auto* main_type = llvm::FunctionType::get(
        llvm::Type::getInt32Ty(context),
        {llvm::Type::getInt32Ty(context),
         llvm::PointerType::getUnqual(context)},
        false);
    auto* main_function = llvm::Function::Create(
        main_type, llvm::GlobalValue::ExternalLinkage, "main", module_builder.module.get());
    auto* entry_block = llvm::BasicBlock::Create(context, "entry", main_function);
    llvm::IRBuilder<llvm::NoFolder> main_builder(context);
    main_builder.SetInsertPoint(entry_block);
    auto* capture_type = llvm::FunctionType::get(
        llvm::Type::getVoidTy(context),
        {llvm::Type::getInt32Ty(context),
         llvm::PointerType::getUnqual(context)},
        false);
    auto* capture = llvm::Function::Create(
        capture_type, llvm::GlobalValue::ExternalLinkage,
        "claw_process_capture", module_builder.module.get());
    main_builder.CreateCall(
        capture, {main_function->getArg(0), main_function->getArg(1)});
    // Stack-overflow guard first, before any user code: installs
    // the SIGSEGV handler on an alternate signal stack so stack
    // exhaustion ends in a named fatal, not a silent SIGSEGV.
    // Once per program; no per-call overhead anywhere else.
    auto* guard_install_type =
        llvm::FunctionType::get(llvm::Type::getVoidTy(context), {}, false);
    auto* guard_install = llvm::Function::Create(
        guard_install_type, llvm::GlobalValue::ExternalLinkage,
        "claw.runtime.stack_guard.install", module_builder.module.get());
    main_builder.CreateCall(guard_install, {});
    llvm::Function* entry_function =
        module_builder.functions_by_symbol.at(program.entry_function->linkage.symbol);
    if (normalize_direct_type(program.entry_function->returnType) == "Unit") {
        main_builder.CreateCall(entry_function, {});
        main_builder.CreateRet(main_builder.getInt32(0));
    } else {
        llvm::Value* result =
            main_builder.CreateCall(entry_function, {}, "entry.result.0");
        main_builder.CreateRet(result);
    }
    return std::move(module_builder.module);
}

} // namespace claw::codegen::direct
