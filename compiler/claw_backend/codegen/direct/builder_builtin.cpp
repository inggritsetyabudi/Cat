#include "claw_backend/codegen/direct/builder_internal.h"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace claw::codegen::direct {
namespace {

std::string tail_segment(std::string_view text) {
    const std::size_t pos = text.rfind('.');
    return pos == std::string_view::npos ? std::string(text)
                                         : std::string(text.substr(pos + 1));
}

} // namespace

void FunctionBuilder::emit_default_into(
    llvm::Value* address, std::string_view type_text) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    const DirectTypeInfo info = type_info(target);
    // A hand-written `implements ... with Default` type is
    // constructed by dispatching to its method exactly once,
    // into the caller's slot: an indirect (sret) return
    // constructs in place, a direct return is stored once.
    // The caller owns the result and drops it exactly once;
    // nothing here drops or copies it. Admission proved the
    // method exists (direct_handwritten_default).
    if (info.kind == DirectTypeKind::Shape ||
        info.kind == DirectTypeKind::Choice) {
        if (const LirFunction* decl = direct_handwritten_default(
                module_builder.program, target)) {
            llvm::Function* callee =
                module_builder.functions_by_symbol.at(decl->linkage.symbol);
            if (decl->returnPassKind == AbiPassKind::Indirect) {
                builder.CreateCall(callee, {address});
            } else {
                llvm::Value* value = builder.CreateCall(
                    callee, {}, temp_name("default.manual"));
                store_to_align(address, target, info.align_bytes, value);
            }
            return;
        }
    }
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    const auto store_buffer = [&](llvm::Value* data, std::int64_t length,
                                  std::int64_t capacity, const char* prefix) {
        llvm::Value* first = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.buffer_type), data, {0},
            temp_name(std::string(prefix) + ".first"));
        llvm::Value* second = builder.CreateInsertValue(
            first, builder.getInt64(length), {1},
            temp_name(std::string(prefix) + ".second"));
        llvm::Value* buffer = builder.CreateInsertValue(
            second, builder.getInt64(capacity), {2},
            temp_name(std::string(prefix) + ".buffer"));
        store_to_align(address, target, info.align_bytes, buffer);
    };
    // Empty Queue header {data, len=0, cap=0, head=0} (i50).
    const auto store_queue_buffer = [&](llvm::Value* data,
                                        const char* prefix) {
        llvm::Value* value = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.queue_buffer_type), data,
            {0}, temp_name(std::string(prefix) + ".first"));
        for (unsigned field = 1; field < 4; ++field) {
            value = builder.CreateInsertValue(
                value, builder.getInt64(0), {field},
                temp_name(std::string(prefix) + ".field"));
        }
        store_to_align(address, target, info.align_bytes, value);
    };
    // Empty Set/Map hashed header {data, live=0, cap=0, used=0,
    // first_live=0} (dense berlubang, i48).
    const auto store_hashed_buffer = [&](llvm::Value* data,
                                         const char* prefix) {
        llvm::Value* value = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.hashed_buffer_type), data,
            {0}, temp_name(std::string(prefix) + ".first"));
        for (unsigned field = 1; field < 5; ++field) {
            value = builder.CreateInsertValue(
                value, builder.getInt64(0), {field},
                temp_name(std::string(prefix) + ".field"));
        }
        store_to_align(address, target, info.align_bytes, value);
    };
    switch (info.kind) {
    case DirectTypeKind::Unit:
        // Zero-size slot; the enclosing aggregate/Array was zeroed
        // before its fields/elements, and a direct Unit result
        // never reaches here.
        return;
    case DirectTypeKind::Bool:
    case DirectTypeKind::Integer:
    case DirectTypeKind::Float:
        store_to_align(address, target, info.align_bytes,
                       llvm::Constant::getNullValue(llvm_type(target)));
        return;
    case DirectTypeKind::Str:
        store_to_align(address, target, info.align_bytes,
                       materialize_string_slice(LirValue{"\"\"", "Str"}));
        return;
    case DirectTypeKind::String: {
        // One freeable byte, exactly like "".to_string(); the
        // byte is the NUL terminator of the empty text (String
        // invariant: ptr[len] == 0, allocation capacity + 1).
        llvm::Value* data = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.string.alloc", pointer_type, {i64_type}),
            {builder.getInt64(1)}, temp_name("default.string.data"));
        builder.CreateStore(builder.getInt8(0), data);
        store_buffer(data, 0, 1, "default.string");
        return;
    }
    case DirectTypeKind::Vec:
    case DirectTypeKind::Set:
    case DirectTypeKind::Map:
    case DirectTypeKind::Queue: {
        // Empty container mirrors the empty literal: one
        // freeable byte and a zeroed header, so growth and
        // drop see the same header shape they already prove.
        llvm::Value* data = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.string.alloc", pointer_type, {i64_type}),
            {builder.getInt64(1)}, temp_name("default.vec.data"));
        if (info.kind == DirectTypeKind::Set ||
            info.kind == DirectTypeKind::Map) {
            store_hashed_buffer(data, "default.hashed");
        } else if (info.kind == DirectTypeKind::Queue) {
            store_queue_buffer(data, "default.queue");
        } else {
            store_buffer(data, 0, 0, "default.vec");
        }
        return;
    }
    case DirectTypeKind::Choice:
        // Admission admits only Maybe[T] here: None for every T.
        construct_choice(address, target, "None", {});
        return;
    case DirectTypeKind::Array: {
        // Zero the inline storage before the per-element
        // defaults, except for a zero-size element: its slots
        // are dummy bytes that are never written as a value,
        // and each element default is itself a 0-byte store.
        if (!direct_is_zero_size(type_info(info.element_type))) {
            llvm::StoreInst* zero = builder.CreateStore(
                llvm::Constant::getNullValue(abi_type(target)), address);
            zero->setAlignment(llvm::Align(info.align_bytes));
        }
        for (std::size_t i = 0; i < info.array_length; ++i) {
            llvm::Value* element = builder.CreateInBoundsGEP(
                abi_type(target), address,
                {builder.getInt64(0), builder.getInt64(i)},
                temp_name("default.array.element.ptr"));
            emit_default_into(element, info.element_type);
        }
        return;
    }
    case DirectTypeKind::Shape:
    case DirectTypeKind::Tuple: {
        llvm::StoreInst* zero = builder.CreateStore(
            llvm::Constant::getNullValue(abi_type(target)), address);
        zero->setAlignment(llvm::Align(info.align_bytes));
        for (std::size_t i = 0; i < info.fields.size(); ++i) {
            llvm::Value* field = builder.CreateInBoundsGEP(
                abi_type(target), address,
                {builder.getInt32(0), builder.getInt32(static_cast<unsigned>(i))},
                temp_name("default.field.ptr"));
            emit_default_into(field, info.fields[i].type);
        }
        return;
    }
    default:
        throw std::runtime_error(
            "internal compiler error: Default.default on type '" + target +
            "' reached native code generation outside the admitted "
            "surface (direct_default_supported).");
    }
}

void FunctionBuilder::build_builtin(const LirCallInst& call) {
    std::string tag = call.builtinTag.value_or(tail_segment(call.callee));
    if (tag == "Set.default" || tag == "Map.default" ||
        tag == "Queue.default" || tag == "Vec.default") {
        // Container-spelled Default is the same empty-container
        // construction as Default.default (admission proved the
        // result type); one lowering path for both spellings.
        tag = "Default.default";
    }
    if (tag == "FString.format") {
        build_fstring(call);
        return;
    }
    if (tag == "Show.show") {
        // Native Show (PRD section 22 point 3): builtin
        // scalar/text is the f-string expansion over the single
        // receiver; a `@derive(Show)` aggregate or container
        // renders through its outlined Show function in
        // construction form, and a hand-written Show receiver
        // (reached through a `T: Show` bound) dispatches to its
        // method. Same owned-String result the caller drops
        // exactly once.
        // Admission proved the receiver surface
        // (direct_show_supported).
        const LirValue& receiver = *call.builtinReceiver;
        const std::string stripped =
            strip_direct_ref(normalize_direct_type(receiver.type));
        const bool builtin_surface = stripped == "Bool" ||
            stripped == "Char" || stripped == "Str" ||
            stripped == "String" || stripped == "Float32" ||
            stripped == "Float64" || is_direct_integer_type(stripped);
        if (!builtin_surface && call.result.has_value()) {
            std::vector<ShowTextPart> parts;
            // materialize_address already reaches the owner's
            // storage for a ref receiver, so render the pointee
            // type (append_show_part's ref case is for a stored
            // borrow field/payload).
            append_show_part(
                parts, materialize_address(receiver, receiver.type),
                stripped);
            values_by_identity[*call.result] = assemble_show_string(parts);
            addresses_by_identity.erase(*call.result);
            return;
        }
        LirCallInst expanded = call;
        expanded.args = {receiver};
        build_fstring(expanded);
        return;
    }
    if (tag == "Default.default") {
        // Default is the zero initial value (PRD section 22
        // point 3): builtin scalar/text/Unit as an SSA value, and
        // containers plus `@derive(Default)` shapes constructed
        // field-by-field into a stack slot whose address is the
        // result identity (the choice-construction pattern), so
        // owned fields are dropped exactly once by the caller.
        // Admission proved the target surface
        // (direct_default_supported); derived choice and
        // generic-parameter Default never reach here. A result
        // nobody binds still constructs exactly once -- a
        // hand-written Default method may have side effects,
        // exactly as an unbound direct call runs it -- into a
        // slot nobody reads, mirroring an unbound ordinary
        // call's result slot.
        const std::string target =
            strip_direct_ref(normalize_direct_type(call.type));
        const DirectTypeInfo info = type_info(target);
        if (info.kind == DirectTypeKind::Vec ||
            info.kind == DirectTypeKind::Set ||
            info.kind == DirectTypeKind::Map ||
            info.kind == DirectTypeKind::Queue ||
            info.kind == DirectTypeKind::Array ||
            info.kind == DirectTypeKind::Choice ||
            info.kind == DirectTypeKind::Shape ||
            info.kind == DirectTypeKind::Tuple) {
            llvm::Value* slot = create_entry_alloca(
                abi_type(target), info.align_bytes,
                temp_name(call.result.has_value()
                              ? sanitize_local_name(*call.result) +
                                    ".default.addr"
                              : "default.unbound.addr"));
            emit_default_into(slot, target);
            if (call.result.has_value()) {
                addresses_by_identity[*call.result] = slot;
                values_by_identity.erase(*call.result);
            }
            return;
        }
        if (!call.result.has_value()) {
            // A scalar/text/Unit zero has no side effect to
            // preserve; an unbound String default would only
            // allocate a buffer nobody frees.
            return;
        }
        llvm::Value* value = nullptr;
        if (target == "String") {
            auto* pointer_type =
                llvm::PointerType::getUnqual(module_builder.context);
            auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
            llvm::Value* data = builder.CreateCall(
                module_builder.runtime_function(
                    "claw.runtime.string.alloc", pointer_type, {i64_type}),
                {builder.getInt64(1)}, temp_name("default.string.data"));
            // The one byte is the empty text's NUL terminator.
            builder.CreateStore(builder.getInt8(0), data);
            llvm::Value* first = builder.CreateInsertValue(
                llvm::PoisonValue::get(module_builder.buffer_type), data, {0},
                temp_name("default.string.first"));
            llvm::Value* second = builder.CreateInsertValue(
                first, builder.getInt64(0), {1},
                temp_name("default.string.second"));
            value = builder.CreateInsertValue(
                second, builder.getInt64(1), {2},
                sanitize_local_name(*call.result));
        } else if (target == "Str") {
            value = materialize_string_slice(LirValue{"\"\"", "Str"});
        } else if (target == "Float32" || target == "Float64") {
            value = llvm::ConstantFP::get(llvm_type(target), 0.0);
        } else if (target == "Unit") {
            value = llvm::Constant::getNullValue(abi_type("Unit"));
        } else {
            value = llvm::ConstantInt::get(llvm_type(target), 0);
        }
        values_by_identity[*call.result] = value;
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag.rfind("Closure.", 0) == 0) {
        build_closure_builtin(call, tag);
        return;
    }
    if (tag == "Hash.hash" || tag == "Equal.equal" ||
        tag == "Set.literal" || tag == "Set.insert" ||
        tag == "Set.contains" || tag == "Set.remove" ||
        tag == "Map.literal" || tag == "Map.insert" ||
        tag == "Map.get" || tag == "Map.get_mut" ||
        tag == "Map.contains" ||
        tag == "Map.remove" ||
        tag == "Queue.push" || tag == "Queue.try_push" ||
        tag == "Queue.pop" ||
        tag == "Set.clear" || tag == "Set.reserve" ||
        tag == "Set.try_reserve" || tag == "Set.shrink_to_fit" ||
        tag == "Map.clear" || tag == "Map.reserve" ||
        tag == "Map.try_reserve" || tag == "Map.shrink_to_fit" ||
        tag == "Queue.clear" || tag == "Queue.reserve" ||
        tag == "Queue.try_reserve" || tag == "Queue.shrink_to_fit" ||
        tag == "Queue.truncate") {
        // Set/Map operations and Queue push/pop; Set/Map/Queue
        // len/is_empty and *.default keep the shared sized/
        // Default paths below/above.
        build_smq_builtin(call, tag);
        return;
    }
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    const auto extract = [&](llvm::Value* aggregate, unsigned index, std::string_view prefix) {
        return builder.CreateExtractValue(aggregate, {index}, temp_name(prefix));
    };
    const auto make_buffer = [&](llvm::Value* data, llvm::Value* length, llvm::Value* capacity,
                                 const char* prefix) {
        llvm::Value* first = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.buffer_type), data, {0},
            temp_name(std::string(prefix) + ".first"));
        llvm::Value* second = builder.CreateInsertValue(
            first, length, {1}, temp_name(std::string(prefix) + ".second"));
        return builder.CreateInsertValue(
            second, capacity, {2}, sanitize_local_name(*call.result));
    };
    // Owned copy of a Str slice {ptr, len}: allocate (one
    // freeable byte when empty, like "".to_string()) and copy
    // the bytes. This is the one Str-to-owned copy path
    // (Str.to_string; String.from is staged for a future
    // non-Str source and never reaches the backend). String
    // invariant (as_c_str, ratified design decision 2026-12-26): the allocation
    // is capacity + 1 bytes and ptr[len] == 0, so the buffer
    // is always a valid C string body; capacity() still
    // reports the text capacity, unchanged.
    const auto copy_str_to_owned = [&](llvm::Value* source, const char* prefix) {
        llvm::Value* pointer = extract(source, 0, "str.ptr");
        llvm::Value* length = extract(source, 1, "str.len");
        llvm::Value* is_empty = builder.CreateICmpEQ(
            length, builder.getInt64(0),
            temp_name(std::string(prefix) + ".empty"));
        llvm::Value* capacity = builder.CreateSelect(
            is_empty, builder.getInt64(1), length,
            temp_name(std::string(prefix) + ".capacity"));
        llvm::Value* allocation = builder.CreateAdd(
            capacity, builder.getInt64(1),
            temp_name(std::string(prefix) + ".allocation"));
        llvm::Value* data = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.string.alloc", pointer_type, {i64_type}),
            {allocation}, temp_name(std::string(prefix) + ".data"));
        builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.string.copy", void_type,
                {pointer_type, pointer_type, i64_type}),
            {data, pointer, length});
        llvm::Value* terminator = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), data,
            {length}, temp_name(std::string(prefix) + ".terminator"));
        builder.CreateStore(builder.getInt8(0), terminator);
        return make_buffer(data, length, capacity, prefix);
    };

    {
        // Integer overflow families (PRD section 22 point 13):
        // "<Type>.checked_add" and siblings. The receiver is the
        // builtin receiver value; tolerate it arriving as args[0]
        // so either lowering shape reaches the same semantics.
        const std::size_t dot = tag.rfind('.');
        if (dot != std::string::npos) {
            const std::string type_text = tag.substr(0, dot);
            const std::string method = tag.substr(dot + 1);
            const std::size_t underscore = method.find('_');
            const std::string family =
                underscore == std::string::npos ? "" : method.substr(0, underscore);
            const std::string op =
                underscore == std::string::npos ? "" : method.substr(underscore + 1);
            const bool is_family = family == "checked" || family == "wrapping" ||
                family == "saturating";
            const bool is_op = op == "add" || op == "sub" || op == "mul" ||
                op == "div" || op == "rem" || op == "neg";
            if (is_family && is_op &&
                (is_signed_direct_integer_type(type_text) ||
                 is_unsigned_direct_integer_type(type_text))) {
                const LirValue* receiver = nullptr;
                std::size_t arg_offset = 0;
                if (call.builtinReceiver.has_value()) {
                    receiver = &*call.builtinReceiver;
                } else if (!call.args.empty()) {
                    receiver = &call.args.front();
                    arg_offset = 1;
                }
                const std::size_t expected_args =
                    arg_offset + (op == "neg" ? 0 : 1);
                if (receiver == nullptr || call.args.size() != expected_args) {
                    throw std::runtime_error(
                        "internal compiler error: builtin '" + tag +
                        "' reached native code generation with the wrong "
                        "receiver/argument shape.");
                }
                const IntegerOverflowMode mode =
                    family == "checked" ? IntegerOverflowMode::Maybe
                    : family == "wrapping" ? IntegerOverflowMode::Wrapping
                                           : IntegerOverflowMode::Saturating;
                const std::string result_name = call.result.has_value()
                    ? sanitize_local_name(*call.result)
                    : temp_name("integer." + method);
                llvm::Value* left = materialize_for(*receiver, type_text);
                const IntegerArithmeticResult computed = op == "neg"
                    ? emit_integer_negation(type_text, left, mode, result_name)
                    : emit_integer_arithmetic(
                          op, type_text, left,
                          materialize_for(call.args[arg_offset], type_text),
                          mode, result_name);
                if (!call.result.has_value()) {
                    return;
                }
                if (family != "checked") {
                    values_by_identity[*call.result] = computed.value;
                    addresses_by_identity.erase(*call.result);
                    return;
                }
                // Maybe[T]: Some(result) in range, None on overflow
                // (checked_div/rem also None on a zero divisor;
                // MIN checked_rem -1 is Some(0)).
                llvm::Value* slot = create_entry_alloca(
                    abi_type(call.type), type_info(call.type).align_bytes,
                    temp_name(result_name + ".integer.checked.addr"));
                llvm::BasicBlock* some_block = inline_block("integer.checked.some");
                llvm::BasicBlock* none_block = inline_block("integer.checked.none");
                llvm::BasicBlock* join_block = inline_block("integer.checked.join");
                builder.CreateCondBr(computed.overflow, none_block, some_block);
                builder.SetInsertPoint(some_block);
                const std::string payload_name = temp_name("integer.checked.value");
                values_by_identity[payload_name] = computed.value;
                construct_choice(
                    slot, call.type, "Some",
                    {LirValue{payload_name, type_text, false}});
                values_by_identity.erase(payload_name);
                builder.CreateBr(join_block);
                builder.SetInsertPoint(none_block);
                construct_choice(slot, call.type, "None", {});
                builder.CreateBr(join_block);
                builder.SetInsertPoint(join_block);
                addresses_by_identity[*call.result] = slot;
                values_by_identity.erase(*call.result);
                return;
            }
        }
    }
    {
        // Safe integer conversion `x.to[T]()` (PRD section 22
        // point 13): tag `<Source>.to[<Target>]`. The range test
        // is the checked form of the `as` cast guard: a value
        // outside the target range is `None`, never a defect and
        // never truncated, in every mode.
        const std::size_t dot = tag.rfind(".to[");
        if (dot != std::string::npos && tag.ends_with("]")) {
            const std::string source_type = tag.substr(0, dot);
            const std::string target_type =
                tag.substr(dot + 4, tag.size() - dot - 5);
            if (!call.result.has_value() || !call.builtinReceiver.has_value()) {
                throw std::runtime_error(
                    "internal compiler error: builtin '" + tag +
                    "' reached native code generation with the wrong "
                    "receiver/result shape.");
            }
            const bool src_signed = is_signed_direct_integer_type(source_type);
            const bool dst_signed = is_signed_direct_integer_type(target_type);
            const unsigned src_width = direct_integer_bit_width(source_type);
            const unsigned dst_width = direct_integer_bit_width(target_type);
            llvm::Value* operand =
                materialize_for(*call.builtinReceiver, source_type);
            llvm::Type* target = llvm_type(target_type);
            const std::string result_name = sanitize_local_name(*call.result);
            llvm::Value* converted = builder.CreateIntCast(
                operand, target, src_signed, temp_name("to.value"));
            const bool provably_fits =
                (src_signed && dst_signed && dst_width >= src_width) ||
                (!src_signed && !dst_signed && dst_width >= src_width) ||
                (!src_signed && dst_signed && dst_width > src_width);
            llvm::Value* in_range = nullptr;
            if (provably_fits) {
                in_range = builder.getTrue();
            } else if (dst_width < src_width) {
                // Narrowing (any sign mix) fits exactly when
                // extending the truncated value back reproduces
                // the operand, mirroring the `as` cast guard.
                llvm::Value* roundtrip = builder.CreateIntCast(
                    converted, operand->getType(), dst_signed,
                    temp_name("to.roundtrip"));
                in_range = builder.CreateICmpEQ(
                    roundtrip, operand, temp_name("to.in_range"));
            } else {
                // Equal/wider with a sign change: only the sign
                // bit can fall outside the target range.
                in_range = builder.CreateICmpSGE(
                    operand,
                    llvm::ConstantInt::get(operand->getType(), 0),
                    temp_name("to.in_range"));
            }
            llvm::Value* slot = create_entry_alloca(
                abi_type(call.type), type_info(call.type).align_bytes,
                temp_name(result_name + ".to.addr"));
            llvm::BasicBlock* some_block = inline_block("to.some");
            llvm::BasicBlock* none_block = inline_block("to.none");
            llvm::BasicBlock* join_block = inline_block("to.join");
            builder.CreateCondBr(in_range, some_block, none_block);
            builder.SetInsertPoint(some_block);
            const std::string payload_name = temp_name("to.payload");
            values_by_identity[payload_name] = converted;
            construct_choice(
                slot, call.type, "Some",
                {LirValue{payload_name, target_type, false}});
            values_by_identity.erase(payload_name);
            builder.CreateBr(join_block);
            builder.SetInsertPoint(none_block);
            construct_choice(slot, call.type, "None", {});
            builder.CreateBr(join_block);
            builder.SetInsertPoint(join_block);
            addresses_by_identity[*call.result] = slot;
            values_by_identity.erase(*call.result);
            return;
        }
    }
    if (tag == "Char.from") {
        if (!call.result.has_value()) {
            return;
        }
        // Maybe[Char]: Some(n) for a Unicode scalar, None for
        // surrogates (U+D800..U+DFFF) and values above U+10FFFF.
        llvm::Value* code = materialize_for(call.args.front(), "UInt32");
        llvm::Value* in_range = builder.CreateICmpULE(
            code, builder.getInt32(0x10FFFF), temp_name("char.from.in_range"));
        llvm::Value* below_surrogate = builder.CreateICmpULT(
            code, builder.getInt32(0xD800), temp_name("char.from.below_surrogate"));
        llvm::Value* above_surrogate = builder.CreateICmpUGT(
            code, builder.getInt32(0xDFFF), temp_name("char.from.above_surrogate"));
        llvm::Value* not_surrogate = builder.CreateOr(
            below_surrogate, above_surrogate, temp_name("char.from.not_surrogate"));
        llvm::Value* valid = builder.CreateAnd(
            in_range, not_surrogate, temp_name("char.from.valid"));
        llvm::Value* slot = create_entry_alloca(
            abi_type(call.type), type_info(call.type).align_bytes,
            temp_name(sanitize_local_name(*call.result) + ".char.from.addr"));
        llvm::BasicBlock* some_block = inline_block("char.from.some");
        llvm::BasicBlock* none_block = inline_block("char.from.none");
        llvm::BasicBlock* join_block = inline_block("char.from.join");
        builder.CreateCondBr(valid, some_block, none_block);
        builder.SetInsertPoint(some_block);
        LirValue payload = call.args.front();
        payload.type = "Char";
        construct_choice(slot, call.type, "Some", {payload});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(none_block);
        construct_choice(slot, call.type, "None", {});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        addresses_by_identity[*call.result] = slot;
        values_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Vec.literal") {
        if (!call.result.has_value()) {
            return;
        }
        const DirectTypeInfo vec = type_info(call.type);
        const DirectTypeInfo element = type_info(vec.element_type);
        // One heap allocation for exactly the literal elements:
        // len == cap == count; empty still allocates one byte so
        // the pointer is freeable and span() is never null.
        const std::size_t bytes = std::max<std::size_t>(
            call.args.size() * direct_slot_stride(element), 1);
        llvm::Value* data = builder.CreateCall(
            module_builder.runtime_function("claw.runtime.string.alloc", pointer_type, {i64_type}),
            {builder.getInt64(bytes)}, temp_name("vec.literal.data"));
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            llvm::Value* operand = materialize_for(call.args[i], vec.element_type);
            llvm::Value* element_pointer = builder.CreateInBoundsGEP(
                slot_abi_type(vec.element_type), data, {builder.getInt64(i)},
                temp_name("vec.literal.element.ptr"));
            store_to_align(element_pointer, vec.element_type, element.align_bytes, operand);
        }
        values_by_identity[*call.result] = make_buffer(
            data, builder.getInt64(call.args.size()),
            builder.getInt64(call.args.size()), "vec.literal");
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Vec.push" || tag == "Vec.try_push" || tag == "Vec.pop") {
        // Growth writes the buffer header back into the owner slot;
        // admission proved the receiver resolves to a real address.
        const LirValue& vec_receiver = *call.builtinReceiver;
        const DirectTypeInfo vec = type_info(
            strip_direct_ref(normalize_direct_type(vec_receiver.type)));
        const DirectTypeInfo element = type_info(vec.element_type);
        llvm::Value* buffer = materialize_address(vec_receiver, vec_receiver.type);
        const auto runtime_call = [&](const char* symbol, llvm::Type* result_type,
                                      std::vector<llvm::Type*> params,
                                      std::vector<llvm::Value*> args,
                                      const char* name) {
            return builder.CreateCall(
                module_builder.runtime_function(symbol, result_type, params),
                args, temp_name(name));
        };
        if (tag == "Vec.push") {
            llvm::Value* slot = runtime_call(
                "claw.runtime.vec.reserve", pointer_type,
                {pointer_type, i64_type, i64_type},
                {buffer, builder.getInt64(direct_slot_stride(element)),
                 builder.getInt64(element.align_bytes)},
                "vec.push.slot");
            llvm::Value* operand =
                materialize_for(call.args.front(), vec.element_type);
            store_to_align(slot, vec.element_type, element.align_bytes, operand);
            builder.CreateCall(
                module_builder.runtime_function(
                    "claw.runtime.vec.commit", void_type, {pointer_type}),
                {buffer});
            return;
        }
        if (!call.result.has_value()) {
            return;
        }
        // Maybe[T]: try_push is None when stored and Some(value) when
        // allocation failed; pop is Some(element) or None when empty.
        const DirectTypeInfo maybe = type_info(call.type);
        llvm::Value* result_slot = create_entry_alloca(
            abi_type(call.type), maybe.align_bytes,
            temp_name(sanitize_local_name(*call.result) + ".vec.growth.addr"));
        const bool fallible_push = tag == "Vec.try_push";
        llvm::Value* slot = runtime_call(
            fallible_push ? "claw.runtime.vec.try_reserve"
                          : "claw.runtime.vec.pop_slot",
            pointer_type,
            fallible_push
                ? std::vector<llvm::Type*>{pointer_type, i64_type, i64_type}
                : std::vector<llvm::Type*>{pointer_type, i64_type},
            fallible_push
                ? std::vector<llvm::Value*>{buffer,
                                            builder.getInt64(direct_slot_stride(element)),
                                            builder.getInt64(element.align_bytes)}
                : std::vector<llvm::Value*>{buffer,
                                            builder.getInt64(direct_slot_stride(element))},
            fallible_push ? "vec.try_push.slot" : "vec.pop.slot");
        llvm::Value* has_slot = builder.CreateICmpNE(
            slot, llvm::ConstantPointerNull::get(
                      llvm::PointerType::getUnqual(module_builder.context)),
            temp_name("vec.growth.ok"));
        llvm::BasicBlock* slot_block = inline_block("vec.growth.slot");
        llvm::BasicBlock* empty_block = inline_block("vec.growth.empty");
        llvm::BasicBlock* join_block = inline_block("vec.growth.join");
        builder.CreateCondBr(has_slot, slot_block, empty_block);
        builder.SetInsertPoint(slot_block);
        if (fallible_push) {
            llvm::Value* operand =
                materialize_for(call.args.front(), vec.element_type);
            store_to_align(slot, vec.element_type, element.align_bytes, operand);
            builder.CreateCall(
                module_builder.runtime_function(
                    "claw.runtime.vec.commit", void_type, {pointer_type}),
                {buffer});
            construct_choice(result_slot, call.type, "None", {});
        } else {
            // Move the element out; len already moved down, so the
            // Vec drop never drops it and the load is the whole
            // transfer, owned elements included.
            const std::string element_name = temp_name("vec.pop.element");
            values_by_identity[element_name] = load_from_align(
                slot, vec.element_type, element.align_bytes, element_name);
            construct_choice(
                result_slot, call.type, "Some",
                {LirValue{element_name, vec.element_type, false}});
            values_by_identity.erase(element_name);
        }
        builder.CreateBr(join_block);
        builder.SetInsertPoint(empty_block);
        if (fallible_push) {
            construct_choice(
                result_slot, call.type, "Some", {call.args.front()});
        } else {
            construct_choice(result_slot, call.type, "None", {});
        }
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        addresses_by_identity[*call.result] = result_slot;
        values_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Vec.clear" || tag == "Vec.truncate" ||
        tag == "Vec.reserve" || tag == "Vec.try_reserve" ||
        tag == "Vec.shrink_to_fit") {
        // Capacity family (D5 ratified 2027-01-01), Vec side.
        // clear/truncate publish the new len before dropping
        // the removed tail exactly once in reverse order, so
        // element Drop code observes the post-operation Vec
        // and capacity is kept for reuse; truncate at or past
        // len is a no-op. reserve(additional) is additive and
        // aborts on allocation failure like push; try_reserve
        // is the failure channel mirroring try_push, returning
        // must-use Maybe[Unit] (Some(()) reserved, None failed
        // with the Vec unchanged). shrink_to_fit may
        // reallocate and promises no exact capacity.
        const LirValue& vec_receiver = *call.builtinReceiver;
        const DirectTypeInfo vec = type_info(
            strip_direct_ref(normalize_direct_type(vec_receiver.type)));
        const DirectTypeInfo element = type_info(vec.element_type);
        llvm::Value* buffer = materialize_address(vec_receiver, vec_receiver.type);
        const auto field_ptr = [&](unsigned index, const char* name) {
            return builder.CreateInBoundsGEP(
                module_builder.buffer_type, buffer,
                {builder.getInt32(0), builder.getInt32(index)},
                temp_name(name));
        };
        const auto load_field = [&](unsigned index, llvm::Type* type,
                                    const char* name) {
            llvm::LoadInst* load = builder.CreateLoad(
                type, field_ptr(index, name), temp_name(name));
            load->setAlignment(llvm::Align(8));
            return load;
        };
        if (tag == "Vec.clear" || tag == "Vec.truncate") {
            llvm::Value* data = load_field(0, pointer_type, "vec.capacity.data");
            llvm::Value* length = load_field(1, i64_type, "vec.capacity.len");
            llvm::Value* keep = builder.getInt64(0);
            if (tag == "Vec.truncate") {
                llvm::Value* wanted =
                    materialize_value(call.args.front(), "USize");
                // USize compares unsigned: a request past len
                // (USize maximum included) keeps everything.
                keep = builder.CreateSelect(
                    builder.CreateICmpULT(
                        wanted, length, temp_name("vec.truncate.shrinks")),
                    wanted, length, temp_name("vec.truncate.keep"));
            }
            llvm::StoreInst* store = builder.CreateStore(
                keep, field_ptr(1, "vec.capacity.len.ptr"));
            store->setAlignment(llvm::Align(8));
            if (element.owned_drop) {
                emit_collection_drop_range(
                    data, keep, length, vec.element_type, false);
            }
            return;
        }
        if (tag == "Vec.shrink_to_fit") {
            builder.CreateCall(
                module_builder.runtime_function(
                    "claw.runtime.vec.shrink", void_type,
                    {pointer_type, i64_type}),
                {buffer,
                 builder.getInt64(direct_slot_stride(element))});
            return;
        }
        llvm::Value* additional =
            materialize_value(call.args.front(), "USize");
        llvm::Value* ok = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.vec.reserve_capacity",
                llvm::Type::getInt1Ty(module_builder.context),
                {pointer_type, i64_type, i64_type, i64_type}),
            {buffer,
             builder.getInt64(direct_slot_stride(element)),
             builder.getInt64(element.align_bytes), additional},
            temp_name("vec.reserve.ok"));
        if (tag == "Vec.reserve") {
            llvm::BasicBlock* done_block = inline_block("vec.reserve.done");
            llvm::BasicBlock* oom_block = inline_block("vec.reserve.oom");
            builder.CreateCondBr(ok, done_block, oom_block);
            builder.SetInsertPoint(oom_block);
            llvm::Function* oom = module_builder.runtime_function(
                "claw.runtime.collection.oom", void_type, {});
            oom->addFnAttr(llvm::Attribute::NoReturn);
            builder.CreateCall(oom, {});
            builder.CreateUnreachable();
            builder.SetInsertPoint(done_block);
            return;
        }
        // try_reserve: Some(()) when the room is reserved,
        // None when allocation failed or the request was
        // unreasonable; the Vec is unchanged on None.
        const DirectTypeInfo maybe = type_info(call.type);
        llvm::Value* result_slot = create_entry_alloca(
            abi_type(call.type), maybe.align_bytes,
            temp_name(call.result.has_value()
                          ? sanitize_local_name(*call.result) +
                                ".vec.try_reserve.addr"
                          : "vec.try_reserve.unbound.addr"));
        llvm::BasicBlock* some_block = inline_block("vec.try_reserve.some");
        llvm::BasicBlock* none_block = inline_block("vec.try_reserve.none");
        llvm::BasicBlock* join_block = inline_block("vec.try_reserve.join");
        builder.CreateCondBr(ok, some_block, none_block);
        builder.SetInsertPoint(some_block);
        const std::string unit_name = temp_name("vec.try_reserve.unit");
        values_by_identity[unit_name] =
            llvm::Constant::getNullValue(abi_type("Unit"));
        construct_choice(
            result_slot, call.type, "Some",
            {LirValue{unit_name, "Unit", false}});
        values_by_identity.erase(unit_name);
        builder.CreateBr(join_block);
        builder.SetInsertPoint(none_block);
        construct_choice(result_slot, call.type, "None", {});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        if (call.result.has_value()) {
            addresses_by_identity[*call.result] = result_slot;
            values_by_identity.erase(*call.result);
        }
        return;
    }
    if (tag == "Array.replace" || tag == "Vec.replace") {
        // Swap one element and return the old value; admission
        // proved the receiver is a mutable place. The old element
        // moves to the caller and the new value moves in, so the
        // swap drops neither, owned elements included. The new value is
        // materialized first so a value read from the same element
        // is captured before the store. The preceding bounds check
        // already trapped an out-of-range index in every mode.
        const LirValue& receiver = *call.builtinReceiver;
        const DirectTypeInfo collection = type_info(
            strip_direct_ref(normalize_direct_type(receiver.type)));
        const std::string element_type = collection.element_type;
        const std::size_t element_align = type_info(element_type).align_bytes;
        llvm::Value* operand = materialize_for(call.args[1], element_type);
        llvm::Value* pointer = index_address(receiver, call.args[0], element_type);
        llvm::Value* old_value = load_from_align(
            pointer, element_type, element_align,
            call.result.has_value() ? sanitize_local_name(*call.result)
                                    : temp_name("replace.old"));
        store_to_align(pointer, element_type, element_align, operand);
        if (call.result.has_value()) {
            values_by_identity[*call.result] = old_value;
            addresses_by_identity.erase(*call.result);
        }
        return;
    }
    if (tag == "Anchor.new") {
        if (!call.result.has_value()) {
            return;
        }
        const DirectTypeInfo anchor = type_info(call.type);
        const DirectTypeInfo payload = type_info(anchor.element_type);
        // One dummy byte for a zero-size payload
        // (direct_slot_stride), never stored into below.
        llvm::Value* cell = builder.CreateCall(
            module_builder.runtime_function("claw.runtime.anchor.alloc", pointer_type, {i64_type}),
            {builder.getInt64(direct_slot_stride(payload))},
            temp_name("anchor.alloc"));
        if (!direct_is_zero_size(payload)) {
            llvm::Value* operand = materialize_for(call.args.front(), anchor.element_type);
            store_to_align(cell, anchor.element_type, payload.align_bytes, operand);
        }
        values_by_identity[*call.result] = cell;
        addresses_by_identity.erase(*call.result);
        return;
    }

    if (tag == "Pool.take") {
        // Static take (ratified design decision): one atomic flag per
        // static. The winner initializes the zeroed inline
        // storage (unique tag, generation 1, len 0) and receives
        // the exclusive ref mut handle -- the global's address,
        // so later pool methods have no per-call overhead. A
        // second take, in any mode, panics.
        if (!call.result.has_value() || !call.builtinReceiver.has_value()) {
            return;
        }
        const LirValue& receiver = *call.builtinReceiver;
        llvm::GlobalVariable* global = module_builder.static_global(
            function.moduleName, receiver.text);
        const LirStatic* decl = find_direct_static(
            module_builder.program, function.moduleName, receiver.text);
        if (global == nullptr || decl == nullptr) {
            throw std::runtime_error(
                "LLVM direct builder could not resolve static pool '" +
                receiver.text + "'.");
        }
        llvm::GlobalVariable* taken =
            module_builder.static_taken_by_symbol.at(decl->link.symbol);
        auto* i8_type = llvm::Type::getInt8Ty(module_builder.context);
        llvm::Value* previous = builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Xchg, taken,
            llvm::ConstantInt::get(i8_type, 1), llvm::MaybeAlign(1),
            llvm::AtomicOrdering::AcquireRelease);
        llvm::Function* current = builder.GetInsertBlock()->getParent();
        auto* claimed_block = llvm::BasicBlock::Create(
            module_builder.context, temp_name("static.take.claimed"), current);
        auto* twice_block = llvm::BasicBlock::Create(
            module_builder.context, temp_name("static.take.twice"), current);
        builder.CreateCondBr(
            builder.CreateICmpEQ(
                previous, llvm::ConstantInt::get(i8_type, 0),
                temp_name("static.take.first")),
            claimed_block, twice_block);
        builder.SetInsertPoint(twice_block);
        llvm::Function* panic = module_builder.runtime_function(
            "claw.runtime.static.take_twice", void_type, {});
        panic->addFnAttr(llvm::Attribute::NoReturn);
        builder.CreateCall(panic, {});
        builder.CreateUnreachable();
        builder.SetInsertPoint(claimed_block);
        const std::string pool_type =
            strip_direct_ref(normalize_direct_type(receiver.type));
        llvm::Value* pool_tag = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.pool.next_tag", i64_type, {}),
            {}, temp_name("static.take.tag"));
        const auto store_header = [&](unsigned index, llvm::Value* value,
                                      const char* name) {
            llvm::Value* field_ptr = builder.CreateInBoundsGEP(
                abi_type(pool_type), global,
                {builder.getInt32(0), builder.getInt32(index)},
                temp_name(std::string(name) + ".ptr"));
            llvm::StoreInst* store = builder.CreateStore(value, field_ptr);
            store->setAlignment(llvm::Align(8));
        };
        store_header(0, pool_tag, "static.take.tag.store");
        store_header(1, builder.getInt64(1), "static.take.generation");
        store_header(2, builder.getInt64(0), "static.take.len");
        values_by_identity[*call.result] = global;
        addresses_by_identity[*call.result] = global;
        return;
    }
    if (tag == "Arena.new" || tag == "Pool.new") {
        if (!call.result.has_value()) {
            return;
        }
        if (tag == "Pool.new") {
            // Inline storage starts empty: {tag, generation=1,
            // len=0, slots poison}. The tag is unique per pool for
            // the life of the process, minted from the same counter
            // as Arena[T] so ids are foreign across profiles.
            llvm::Value* pool_tag = builder.CreateCall(
                module_builder.runtime_function(
                    "claw.runtime.pool.next_tag", i64_type, {}),
                {}, temp_name("pool.new.tag"));
            llvm::Type* pool_type = abi_type(call.type);
            llvm::Value* value = builder.CreateInsertValue(
                llvm::PoisonValue::get(pool_type), pool_tag, {0},
                temp_name("pool.new.first"));
            value = builder.CreateInsertValue(
                value, builder.getInt64(1), {1}, temp_name("pool.new.second"));
            value = builder.CreateInsertValue(
                value, builder.getInt64(0), {2},
                sanitize_local_name(*call.result));
            values_by_identity[*call.result] = value;
            addresses_by_identity.erase(*call.result);
            return;
        }
        const DirectTypeInfo arena = type_info(call.type);
        const DirectTypeInfo payload = type_info(arena.element_type);
        // The runtime stride is direct_slot_stride, the same
        // one-byte dummy a zero-size payload takes in every
        // other container; alignment is at least 1 by layout.
        llvm::Value* handle = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.arena.new", pointer_type, {i64_type, i64_type}),
            {builder.getInt64(direct_slot_stride(payload)),
             builder.getInt64(payload.align_bytes)},
            temp_name("arena.new"));
        values_by_identity[*call.result] = handle;
        addresses_by_identity.erase(*call.result);
        return;
    }
    // Arena[T] heap and Pool[T, N] inline share the identical API;
    // only storage access differs (runtime handle vs inline fields
    // at the owner's address, admission proved the Pool place).
    if (tag == "Arena.alloc" || tag == "Arena.try_alloc" ||
        tag == "Arena.get" || tag == "Arena.get_mut" ||
        tag == "Arena.try_get" || tag == "Arena.try_get_mut" ||
        tag == "Arena.reset" || tag == "Arena.len" ||
        tag == "Pool.alloc" || tag == "Pool.try_alloc" ||
        tag == "Pool.get" || tag == "Pool.get_mut" ||
        tag == "Pool.try_get" || tag == "Pool.try_get_mut" ||
        tag == "Pool.reset" || tag == "Pool.len") {
        const bool is_pool = tag.rfind("Pool.", 0) == 0;
        const std::string fam = is_pool ? "pool" : "arena";
        const std::string method_name = tail_segment(tag);
        const LirValue& arena_receiver = *call.builtinReceiver;
        const DirectTypeInfo arena = type_info(
            strip_direct_ref(normalize_direct_type(arena_receiver.type)));
        const std::string payload_type = arena.element_type;
        const std::string pool_type =
            strip_direct_ref(normalize_direct_type(arena_receiver.type));
        llvm::Value* handle = is_pool
            ? nullptr
            : materialize_value(arena_receiver, arena_receiver.type);
        llvm::Value* pool_address = is_pool
            ? materialize_address(arena_receiver, arena_receiver.type)
            : nullptr;
        const auto runtime_call = [&](const char* symbol, llvm::Type* result_type,
                                      std::vector<llvm::Type*> params,
                                      std::vector<llvm::Value*> args,
                                      const char* name) {
            return builder.CreateCall(
                module_builder.runtime_function(symbol, result_type, params),
                args, temp_name(name));
        };
        const auto defect_function = [&](const char* symbol) {
            llvm::Function* function =
                module_builder.runtime_function(symbol, void_type, {});
            function->addFnAttr(llvm::Attribute::NoReturn);
            return function;
        };
        // Pool header fields: 0 tag, 1 generation, 2 len.
        const auto load_pool_field = [&](unsigned index, const char* name) {
            llvm::Value* field_ptr = builder.CreateInBoundsGEP(
                abi_type(pool_type), pool_address,
                {builder.getInt32(0), builder.getInt32(index)},
                temp_name(std::string(name) + ".ptr"));
            llvm::LoadInst* load = builder.CreateLoad(
                i64_type, field_ptr, temp_name(name));
            load->setAlignment(llvm::Align(8));
            return static_cast<llvm::Value*>(load);
        };
        const auto store_pool_field = [&](unsigned index, llvm::Value* value,
                                          const char* name) {
            llvm::Value* field_ptr = builder.CreateInBoundsGEP(
                abi_type(pool_type), pool_address,
                {builder.getInt32(0), builder.getInt32(index)},
                temp_name(std::string(name) + ".ptr"));
            llvm::StoreInst* store = builder.CreateStore(value, field_ptr);
            store->setAlignment(llvm::Align(8));
        };
        const auto len_value = [&]() {
            return is_pool
                ? load_pool_field(2, "pool.len")
                : runtime_call("claw.runtime.arena.len", i64_type,
                               {pointer_type}, {handle}, "arena.len");
        };
        const auto slot_at = [&](llvm::Value* index) -> llvm::Value* {
            if (is_pool) {
                return builder.CreateInBoundsGEP(
                    abi_type(pool_type), pool_address,
                    {builder.getInt32(0), builder.getInt32(3), index},
                    temp_name("pool.slot"));
            }
            return runtime_call(
                "claw.runtime.arena.slot", pointer_type,
                {pointer_type, i64_type}, {handle, index}, "arena.slot");
        };
        if (method_name == "len") {
            if (call.result.has_value()) {
                values_by_identity[*call.result] = len_value();
                addresses_by_identity.erase(*call.result);
            }
            return;
        }
        if (method_name == "reset") {
            // Drop owned payloads in reverse allocation order, then
            // len = 0 and generation rises; Arena capacity and Pool
            // inline slots are retained for reuse.
            if (is_pool) {
                emit_pool_drop_payloads(pool_address, pool_type);
                llvm::Value* generation =
                    load_pool_field(1, "pool.reset.generation");
                store_pool_field(2, builder.getInt64(0), "pool.reset.len");
                store_pool_field(
                    1, builder.CreateAdd(generation, builder.getInt64(1),
                                         temp_name("pool.reset.next.generation")),
                    "pool.reset.generation.store");
            } else {
                emit_arena_drop_payloads(handle, payload_type);
                builder.CreateCall(
                    module_builder.runtime_function(
                        "claw.runtime.arena.reset", void_type, {pointer_type}),
                    {handle});
            }
            return;
        }
        if (method_name == "alloc" || method_name == "try_alloc") {
            const bool fallible = method_name == "try_alloc";
            llvm::Value* index = len_value();
            llvm::Value* generation = is_pool
                ? load_pool_field(1, "pool.alloc.generation")
                : runtime_call("claw.runtime.arena.generation", i64_type,
                               {pointer_type}, {handle},
                               "arena.alloc.generation");
            llvm::Value* owner_tag = is_pool
                ? load_pool_field(0, "pool.alloc.tag")
                : runtime_call("claw.runtime.arena.tag", i64_type,
                               {pointer_type}, {handle}, "arena.alloc.tag");
            llvm::Value* slot = nullptr;
            llvm::Value* has_room = nullptr;
            if (is_pool) {
                // Pool-full is OOM: alloc aborts, try_alloc is None.
                // The slot GEP at index == capacity is one past the
                // slots array and is never dereferenced on that path.
                has_room = builder.CreateICmpSLT(
                    index, builder.getInt64(arena.array_length),
                    temp_name("pool.alloc.has_room"));
                slot = slot_at(index);
            } else {
                slot = runtime_call(
                    fallible ? "claw.runtime.arena.try_reserve"
                             : "claw.runtime.arena.reserve",
                    pointer_type, {pointer_type}, {handle},
                    "arena.alloc.slot");
                has_room = builder.CreateICmpNE(
                    slot, llvm::ConstantPointerNull::get(
                              llvm::PointerType::getUnqual(
                                  module_builder.context)),
                    temp_name("arena.try_alloc.ok"));
            }
            const auto make_id = [&]() {
                llvm::Type* id_type = abi_type("Id[" + payload_type + "]");
                llvm::Value* id = builder.CreateInsertValue(
                    llvm::PoisonValue::get(id_type), index, {0},
                    temp_name(fam + ".id.first"));
                id = builder.CreateInsertValue(
                    id, generation, {1}, temp_name(fam + ".id.second"));
                return builder.CreateInsertValue(
                    id, owner_tag, {2}, temp_name(fam + ".id"));
            };
            const auto store_and_commit = [&]() {
                const DirectTypeInfo payload = type_info(payload_type);
                // A zero-size payload stores 0 bytes; its dummy
                // slot byte is never written as a value.
                if (!direct_is_zero_size(payload)) {
                    llvm::Value* operand =
                        materialize_for(call.args.front(), payload_type);
                    store_to_align(slot, payload_type, payload.align_bytes, operand);
                }
                if (is_pool) {
                    store_pool_field(
                        2,
                        builder.CreateAdd(index, builder.getInt64(1),
                                          temp_name("pool.alloc.next.len")),
                        "pool.alloc.len.store");
                } else {
                    builder.CreateCall(
                        module_builder.runtime_function(
                            "claw.runtime.arena.commit", void_type, {pointer_type}),
                        {handle});
                }
            };
            if (!fallible) {
                if (is_pool) {
                    emit_defect_branch(
                        builder.CreateNot(has_room, temp_name("pool.alloc.full")),
                        defect_function("claw.runtime.pool.full"),
                        "pool.alloc");
                }
                store_and_commit();
                if (call.result.has_value()) {
                    values_by_identity[*call.result] = make_id();
                    addresses_by_identity.erase(*call.result);
                }
                return;
            }
            if (!call.result.has_value()) {
                return;
            }
            // Maybe[Id[T]]: Some(id) on success; on allocation
            // failure (or a full pool) the moved value is dropped
            // exactly once.
            const DirectTypeInfo maybe = type_info(call.type);
            llvm::Value* result_slot = create_entry_alloca(
                abi_type(call.type), maybe.align_bytes,
                temp_name(sanitize_local_name(*call.result) + "." + fam +
                          ".try_alloc.addr"));
            llvm::BasicBlock* some_block = inline_block(fam + ".try_alloc.some");
            llvm::BasicBlock* none_block = inline_block(fam + ".try_alloc.none");
            llvm::BasicBlock* join_block = inline_block(fam + ".try_alloc.join");
            builder.CreateCondBr(has_room, some_block, none_block);
            builder.SetInsertPoint(some_block);
            store_and_commit();
            {
                const std::string id_name = temp_name(fam + ".try_alloc.id");
                values_by_identity[id_name] = make_id();
                construct_choice(
                    result_slot, call.type, "Some",
                    {LirValue{id_name, "Id[" + payload_type + "]", false}});
                values_by_identity.erase(id_name);
            }
            builder.CreateBr(join_block);
            builder.SetInsertPoint(none_block);
            if (type_info(payload_type).owned_drop) {
                llvm::Value* value_address =
                    materialize_address(call.args.front(), payload_type);
                emit_owned_drop(payload_type, value_address);
            }
            construct_choice(result_slot, call.type, "None", {});
            builder.CreateBr(join_block);
            builder.SetInsertPoint(join_block);
            addresses_by_identity[*call.result] = result_slot;
            values_by_identity.erase(*call.result);
            return;
        }
        // get / get_mut / try_get / try_get_mut over an Id[T] argument.
        llvm::Value* id_value = materialize_for(call.args.front(), call.args.front().type);
        llvm::Value* index = extract(id_value, 0, fam + ".id.index");
        llvm::Value* generation = extract(id_value, 1, fam + ".id.generation");
        llvm::Value* id_tag = extract(id_value, 2, fam + ".id.tag");
        if (method_name == "get" || method_name == "get_mut") {
            llvm::Value* slot = nullptr;
            if (is_pool) {
                // Debug panics on foreign/stale id; release keeps
                // only the bounds check, mirroring arena.check.
                // Stale and bounds share the panic_invalid_id
                // defect so both modes print the same combined
                // message (see runtime_memory.cpp).
                if (!module_builder.release) {
                    emit_defect_branch(
                        builder.CreateICmpNE(
                            id_tag, load_pool_field(0, "pool.get.tag"),
                            temp_name("pool.get.foreign")),
                        defect_function("claw.runtime.pool.panic_foreign"),
                        "pool.get.foreign");
                    emit_defect_branch(
                        builder.CreateICmpNE(
                            generation,
                            load_pool_field(1, "pool.get.generation"),
                            temp_name("pool.get.stale")),
                        defect_function("claw.runtime.pool.panic_invalid_id"),
                        "pool.get.stale");
                }
                llvm::Value* in_bounds = builder.CreateAnd(
                    builder.CreateICmpSGE(index, builder.getInt64(0),
                                          temp_name("pool.get.index.nonnegative")),
                    builder.CreateICmpSLT(index, len_value(),
                                          temp_name("pool.get.index.within")),
                    temp_name("pool.get.in_bounds"));
                emit_defect_branch(
                    builder.CreateNot(in_bounds, temp_name("pool.get.out_of_bounds")),
                    defect_function("claw.runtime.pool.panic_invalid_id"),
                    "pool.get.bounds");
                slot = slot_at(index);
            } else {
                slot = runtime_call(
                    "claw.runtime.arena.check", pointer_type,
                    {pointer_type, i64_type, i64_type, i64_type, i64_type},
                    {handle, index, generation, id_tag,
                     builder.getInt64(module_builder.release ? 0 : 1)},
                    "arena.get.slot");
            }
            if (call.result.has_value()) {
                addresses_by_identity[*call.result] = slot;
                values_by_identity.erase(*call.result);
            }
            return;
        }
        if (!call.result.has_value()) {
            return;
        }
        // Result[ref T, ArenaError]: never panics; tag and generation
        // are checked in every profile.
        llvm::Value* error_code = nullptr;
        if (is_pool) {
            llvm::Value* foreign = builder.CreateICmpNE(
                id_tag, load_pool_field(0, "pool.try_get.tag"),
                temp_name("pool.try_get.foreign"));
            llvm::Value* stale = builder.CreateICmpNE(
                generation, load_pool_field(1, "pool.try_get.generation"),
                temp_name("pool.try_get.stale"));
            llvm::Value* in_bounds = builder.CreateAnd(
                builder.CreateICmpSGE(index, builder.getInt64(0),
                                      temp_name("pool.try_get.index.nonnegative")),
                builder.CreateICmpSLT(index, len_value(),
                                      temp_name("pool.try_get.index.within")),
                temp_name("pool.try_get.in_bounds"));
            error_code = builder.CreateSelect(
                foreign, builder.getInt64(2),
                builder.CreateSelect(
                    stale, builder.getInt64(1),
                    builder.CreateSelect(
                        in_bounds, builder.getInt64(0), builder.getInt64(3),
                        temp_name("pool.try_get.bounds.code")),
                    temp_name("pool.try_get.stale.code")),
                temp_name("pool.try_get.code"));
        } else {
            error_code = runtime_call(
                "claw.runtime.arena.try_check", i64_type,
                {pointer_type, i64_type, i64_type, i64_type},
                {handle, index, generation, id_tag}, "arena.try_get.code");
        }
        const DirectTypeInfo result_info = type_info(call.type);
        llvm::Value* result_slot = create_entry_alloca(
            abi_type(call.type), result_info.align_bytes,
            temp_name(sanitize_local_name(*call.result) + "." + fam +
                      ".try_get.addr"));
        const DirectCaseInfo* ok_case = nullptr;
        const DirectCaseInfo* err_case = nullptr;
        for (const DirectCaseInfo& item : result_info.cases) {
            if (item.name == "Ok") {
                ok_case = &item;
            } else {
                err_case = &item;
            }
        }
        const auto case_index_of = [&](const DirectCaseInfo* item) {
            return static_cast<unsigned>(item - result_info.cases.data());
        };
        const auto construct_result = [&](const DirectCaseInfo* item,
                                          llvm::Value* payload_value,
                                          llvm::Type* payload_llvm_type) {
            llvm::StoreInst* zero = builder.CreateStore(
                llvm::Constant::getNullValue(abi_type(call.type)), result_slot);
            zero->setAlignment(llvm::Align(result_info.align_bytes));
            llvm::Value* tag_ptr = builder.CreateInBoundsGEP(
                abi_type(call.type), result_slot,
                {builder.getInt32(0), builder.getInt32(0)},
                temp_name(fam + ".try_get.tag.ptr"));
            llvm::StoreInst* tag_store = builder.CreateStore(
                builder.getInt32(case_index_of(item)), tag_ptr);
            tag_store->setAlignment(llvm::Align(result_info.tag_size_bytes));
            if (payload_value != nullptr) {
                llvm::Value* payload_ptr = builder.CreateInBoundsGEP(
                    llvm::Type::getInt8Ty(module_builder.context), result_slot,
                    {builder.getInt64(result_info.payload_offset_bytes)},
                    temp_name(fam + ".try_get.payload.ptr"));
                llvm::StoreInst* payload_store =
                    builder.CreateStore(payload_value, payload_ptr);
                payload_store->setAlignment(llvm::Align(
                    item->payload_fields.empty() ? 1
                                                 : item->payload_fields[0].align_bytes));
                (void)payload_llvm_type;
            }
        };
        llvm::Value* is_ok = builder.CreateICmpEQ(
            error_code, builder.getInt64(0), temp_name(fam + ".try_get.is_ok"));
        llvm::BasicBlock* ok_block = inline_block(fam + ".try_get.ok");
        llvm::BasicBlock* err_block = inline_block(fam + ".try_get.err");
        llvm::BasicBlock* join_block = inline_block(fam + ".try_get.join");
        builder.CreateCondBr(is_ok, ok_block, err_block);
        builder.SetInsertPoint(ok_block);
        construct_result(ok_case, slot_at(index), pointer_type);
        builder.CreateBr(join_block);
        builder.SetInsertPoint(err_block);
        {
            // Map the runtime code to the ArenaError case by name so
            // a declared ArenaError in any case order stays correct.
            const DirectTypeInfo error_info = type_info("ArenaError");
            const auto error_case_index = [&](const char* name) {
                for (std::size_t i = 0; i < error_info.cases.size(); ++i) {
                    if (error_info.cases[i].name == name) {
                        return static_cast<unsigned>(i);
                    }
                }
                return 0u;
            };
            llvm::Value* error_tag = builder.CreateSelect(
                builder.CreateICmpEQ(error_code, builder.getInt64(1),
                                     temp_name(fam + ".try_get.stale")),
                builder.getInt32(error_case_index("StaleId")),
                builder.CreateSelect(
                    builder.CreateICmpEQ(error_code, builder.getInt64(2),
                                         temp_name(fam + ".try_get.foreign")),
                    builder.getInt32(error_case_index("ForeignId")),
                    builder.getInt32(error_case_index("OutOfBounds"))),
                    temp_name(fam + ".try_get.error.tag"));
            llvm::Value* error_value = builder.CreateInsertValue(
                llvm::PoisonValue::get(abi_type("ArenaError")), error_tag, {0},
                temp_name(fam + ".try_get.error"));
            construct_result(err_case, error_value, abi_type("ArenaError"));
        }
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        addresses_by_identity[*call.result] = result_slot;
        values_by_identity.erase(*call.result);
        return;
    }

    const LirValue& receiver = *call.builtinReceiver;
    if (tag == "Array.span" || tag == "Vec.span" ||
        tag == "Array.try_span" || tag == "Vec.try_span") {
        // Span views (PRD section 22 point 4): span() covers the
        // whole owner; span(a, b) is the half-open range [a, b)
        // and traps when a > b or b > len in every mode (the
        // named span bounds defect, like index bounds);
        // try_span(a, b)
        // returns Maybe[Span[T]] and never traps.
        if (!call.result.has_value()) {
            return;
        }
        const bool is_array = tag.starts_with("Array.");
        const bool fallible = tag.ends_with("try_span");
        const DirectTypeInfo owner_info =
            type_info(strip_direct_ref(normalize_direct_type(receiver.type)));
        llvm::Value* owner_pointer = nullptr;
        llvm::Value* owner_length = nullptr;
        if (is_array) {
            owner_pointer = materialize_address(receiver, receiver.type);
            owner_length = builder.getInt64(owner_info.array_length);
        } else {
            llvm::Value* vec_value = materialize_value(receiver, receiver.type);
            owner_pointer = extract(vec_value, 0, "vec.ptr");
            owner_length = extract(vec_value, 1, "vec.len");
        }
        llvm::Value* start = builder.getInt64(0);
        llvm::Value* length = owner_length;
        llvm::Value* in_range = nullptr;
        if (call.args.size() == 2) {
            start = materialize_for(call.args[0], "USize");
            llvm::Value* end = materialize_for(call.args[1], "USize");
            llvm::Value* ordered = builder.CreateICmpULE(
                start, end, temp_name("span.range.ordered"));
            llvm::Value* within = builder.CreateICmpULE(
                end, owner_length, temp_name("span.range.within"));
            in_range = builder.CreateAnd(ordered, within, temp_name("span.range.valid"));
            length = builder.CreateSub(end, start, temp_name("span.range.len"));
        }
        const auto make_span = [&](llvm::Value* span_start, llvm::Value* span_length) {
            llvm::Value* element_pointer = builder.CreateInBoundsGEP(
                slot_abi_type(owner_info.element_type), owner_pointer,
                {span_start}, temp_name("span.range.ptr"));
            llvm::Value* base = builder.CreateInsertValue(
                llvm::PoisonValue::get(module_builder.slice_type), element_pointer, {0},
                temp_name("span.range.base"));
            return builder.CreateInsertValue(
                base, span_length, {1}, sanitize_local_name(*call.result));
        };
        if (!fallible) {
            // The LIR bounds-check instruction before this call
            // already defected on out-of-range bounds.
            values_by_identity[*call.result] = make_span(start, length);
            addresses_by_identity.erase(*call.result);
            return;
        }
        llvm::Value* slot = create_entry_alloca(
            abi_type(call.type), type_info(call.type).align_bytes,
            temp_name(sanitize_local_name(*call.result) + ".try_span.addr"));
        llvm::BasicBlock* some_block = inline_block("span.try_span.some");
        llvm::BasicBlock* none_block = inline_block("span.try_span.none");
        llvm::BasicBlock* join_block = inline_block("span.try_span.join");
        builder.CreateCondBr(in_range, some_block, none_block);
        builder.SetInsertPoint(some_block);
        const std::string payload_name = temp_name("span.try_span.value");
        values_by_identity[payload_name] = make_span(start, length);
        construct_choice(
            slot, call.type, "Some",
            {LirValue{payload_name, "Span[" + owner_info.element_type + "]", false}});
        values_by_identity.erase(payload_name);
        builder.CreateBr(join_block);
        builder.SetInsertPoint(none_block);
        construct_choice(slot, call.type, "None", {});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        addresses_by_identity[*call.result] = slot;
        values_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Array.len" || tag == "Array.is_empty") {
        // The length is the compile-time N in Array[T, N] (N >= 1,
        // so is_empty is always false); there is no header field
        // to extract and the receiver is never materialized, so
        // plain, owned-element, field and ref receivers all take
        // the same constant path.
        if (!call.result.has_value()) {
            return;
        }
        const DirectTypeInfo array = type_info(
            strip_direct_ref(normalize_direct_type(receiver.type)));
        values_by_identity[*call.result] = tag == "Array.len"
            ? builder.getInt64(array.array_length)
            : builder.getInt1(array.array_length == 0);
        addresses_by_identity.erase(*call.result);
        return;
    }
    llvm::Value* receiver_value = materialize_value(receiver, receiver.type);
    if (tag == "Anchor.get") {
        if (call.result.has_value()) {
            addresses_by_identity[*call.result] = receiver_value;
            values_by_identity.erase(*call.result);
        }
        return;
    }
    const std::string method = tail_segment(tag);
    if (method == "len" || method == "chars_count" ||
        method == "is_empty" || method == "capacity") {
        // Str/Span are slices {ptr,len}; String is a buffer
        // {ptr,len,cap}; the header length field is always
        // the UTF-8 byte count, so text `len()` reads it in
        // O(1) (author correction 2027-01-01, as in Rust).
        // `chars_count()` is the explicit character question:
        // the runtime helper counts Unicode scalar values as
        // the non-continuation UTF-8 bytes (valid UTF-8 is
        // guaranteed by construction; no grapheme clustering).
        const unsigned field = method == "capacity" ? 2 : 1;
        llvm::Value* field_value = extract(
            receiver_value, field, method == "capacity" ? "string.cap" : "builtin.len");
        if (!call.result.has_value()) {
            return;
        }
        llvm::Value* result = nullptr;
        if (method == "is_empty") {
            result = builder.CreateICmpEQ(
                field_value, builder.getInt64(0),
                sanitize_local_name(*call.result));
        } else if (method == "chars_count") {
            auto* pointer_type =
                llvm::PointerType::getUnqual(module_builder.context);
            auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
            llvm::Value* data = extract(receiver_value, 0, "text.data");
            result = builder.CreateCall(
                module_builder.runtime_function(
                    "claw.runtime.str.scalar_len", i64_type,
                    {pointer_type, i64_type}),
                {data, field_value},
                sanitize_local_name(*call.result));
        } else {
            result = builder.CreateAdd(
                builder.getInt64(0), field_value,
                sanitize_local_name(*call.result));
        }
        values_by_identity[*call.result] = result;
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (method == "starts_with" || method == "ends_with" || method == "contains") {
        // Runtime helpers take pointers to slice structs and compare
        // exact UTF-8 bytes; empty needle matches, as on the text path.
        llvm::Value* receiver_address = materialize_address(receiver, receiver.type);
        llvm::Value* argument_address =
            materialize_address(call.args.front(), call.args.front().type);
        llvm::Value* matched = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.str." + method, builder.getInt1Ty(),
                {pointer_type, pointer_type}),
            {receiver_address, argument_address},
            call.result.has_value() ? sanitize_local_name(*call.result) : "");
        if (call.result.has_value()) {
            values_by_identity[*call.result] = matched;
            addresses_by_identity.erase(*call.result);
        }
        return;
    }
    if (method == "as_bytes" || method == "as_mut_bytes") {
        if (!call.result.has_value()) {
            return;
        }
        // Confined byte borrow: the slice pair {ptr, len} of
        // the owner's storage, no allocation and no copy.
        // Text/Vec/Span receivers already carry {ptr, len} as
        // their first fields; an Array receiver lends its
        // inline element address and static length. An empty
        // buffer lends a valid one-byte dummy address instead
        // of a null/dangling/one-past pointer, so the foreign
        // (pointer, 0) pair is always well-defined; the dummy
        // is writable for the mutable form and lives in the
        // entry block for the whole frame, which covers the
        // borrow's confined local lifetime.
        const std::string receiver_stripped =
            strip_direct_ref(normalize_direct_type(receiver.type));
        const DirectTypeInfo receiver_info = type_info(receiver_stripped);
        llvm::Value* pointer = nullptr;
        llvm::Value* length = nullptr;
        if (receiver_info.kind == DirectTypeKind::Array) {
            pointer = materialize_address(receiver, receiver.type);
            length = builder.getInt64(receiver_info.array_length);
        } else {
            pointer = extract(receiver_value, 0, "bytes.ptr");
            length = extract(receiver_value, 1, "bytes.len");
        }
        llvm::Value* dummy = create_entry_alloca(
            builder.getInt8Ty(), 1, temp_name("bytes.empty.dummy"));
        builder.CreateStore(builder.getInt8(0), dummy);
        llvm::Value* is_empty = builder.CreateICmpEQ(
            length, builder.getInt64(0), temp_name("bytes.empty"));
        pointer = builder.CreateSelect(
            is_empty, dummy, pointer, temp_name("bytes.data"));
        llvm::Value* base = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.slice_type), pointer,
            {0}, temp_name("bytes.base"));
        values_by_identity[*call.result] = builder.CreateInsertValue(
            base, length, {1}, sanitize_local_name(*call.result));
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "String.as_str") {
        if (!call.result.has_value()) {
            return;
        }
        // Borrow without allocating: the view is the owner's
        // {ptr, len} prefix, bound to the owner by sema/MIR
        // provenance (viewReturnFromReceiver).
        llvm::Value* pointer = extract(receiver_value, 0, "string.ptr");
        llvm::Value* length = extract(receiver_value, 1, "string.len");
        llvm::Value* base = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.slice_type), pointer, {0},
            temp_name("string.as_str.base"));
        values_by_identity[*call.result] = builder.CreateInsertValue(
            base, length, {1}, sanitize_local_name(*call.result));
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Str.as_str") {
        if (!call.result.has_value()) {
            return;
        }
        // Identity borrow (ratified design decision, 2026-12-23): the receiver is
        // already a {ptr, len} view, so the result is the same
        // slice value -- no allocation, no copy; provenance
        // keeps it bound to the receiver's source owner.
        values_by_identity[*call.result] = receiver_value;
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Str.to_string") {
        if (!call.result.has_value()) {
            return;
        }
        // Owned copy (ratified design decision, 2026-12-23): allocate and copy the
        // viewed bytes; the result is free of the source and
        // drops exactly once.
        values_by_identity[*call.result] =
            copy_str_to_owned(receiver_value, "str.to_string");
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Str.as_c_str" || tag == "String.as_c_str") {
        if (!call.result.has_value()) {
            return;
        }
        // Borrowed C string (ratified design decision, 2026-12-26): no allocation,
        // no copy -- the Ok payload is the receiver's own data
        // pointer. Representation proof: a Str literal global
        // is len + 1 bytes with a NUL terminator
        // (intern_string), and every String buffer allocates
        // capacity + 1 with ptr[len] == 0 (copy_str_to_owned,
        // clone, default, Show assembly), so for every Str the
        // byte at ptr[len] is readable: it is the terminator
        // for a whole view, or the following source byte for a
        // sub-view. The O(n) scan rejects an interior NUL as
        // Fail(InteriorNul) -- never a truncation -- and a
        // following byte that is not NUL as
        // Fail(NotTerminated), instead of allocating a copy.
        llvm::Value* pointer = extract(receiver_value, 0, "text.ptr");
        llvm::Value* length = extract(receiver_value, 1, "text.len");
        llvm::Value* index_slot = create_entry_alloca(
            i64_type, 8, temp_name("as_c_str.index.addr"));
        llvm::Value* interior_slot = create_entry_alloca(
            builder.getInt1Ty(), 1, temp_name("as_c_str.interior.addr"));
        builder.CreateStore(builder.getInt64(0), index_slot);
        builder.CreateStore(builder.getFalse(), interior_slot);
        llvm::BasicBlock* scan_block = inline_block("as_c_str.scan");
        llvm::BasicBlock* scan_body = inline_block("as_c_str.scan.body");
        llvm::BasicBlock* scan_done = inline_block("as_c_str.scan.done");
        builder.CreateBr(scan_block);
        builder.SetInsertPoint(scan_block);
        llvm::Value* index = builder.CreateLoad(
            i64_type, index_slot, temp_name("as_c_str.index"));
        llvm::Value* within = builder.CreateICmpSLT(
            index, length, temp_name("as_c_str.within"));
        builder.CreateCondBr(within, scan_body, scan_done);
        builder.SetInsertPoint(scan_body);
        llvm::Value* byte_pointer = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), pointer,
            {index}, temp_name("as_c_str.byte.ptr"));
        llvm::Value* byte = builder.CreateLoad(
            builder.getInt8Ty(), byte_pointer,
            temp_name("as_c_str.byte"));
        llvm::Value* is_nul = builder.CreateICmpEQ(
            byte, builder.getInt8(0), temp_name("as_c_str.is_nul"));
        llvm::Value* interior = builder.CreateLoad(
            builder.getInt1Ty(), interior_slot,
            temp_name("as_c_str.interior"));
        builder.CreateStore(
            builder.CreateOr(interior, is_nul,
                             temp_name("as_c_str.interior.next")),
            interior_slot);
        builder.CreateStore(
            builder.CreateAdd(index, builder.getInt64(1),
                              temp_name("as_c_str.index.next")),
            index_slot);
        builder.CreateBr(scan_block);
        builder.SetInsertPoint(scan_done);
        llvm::Value* has_interior = builder.CreateLoad(
            builder.getInt1Ty(), interior_slot,
            temp_name("as_c_str.has_interior"));
        llvm::Value* terminator_pointer = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), pointer,
            {length}, temp_name("as_c_str.terminator.ptr"));
        llvm::Value* terminator = builder.CreateLoad(
            builder.getInt8Ty(), terminator_pointer,
            temp_name("as_c_str.terminator"));
        llvm::Value* terminated = builder.CreateICmpEQ(
            terminator, builder.getInt8(0),
            temp_name("as_c_str.terminated"));

        const DirectTypeInfo result_info = type_info(call.type);
        llvm::Value* result_slot = create_entry_alloca(
            abi_type(call.type), result_info.align_bytes,
            temp_name(sanitize_local_name(*call.result) +
                      ".as_c_str.addr"));
        const auto error_value = [&](const char* case_name) {
            const DirectTypeInfo error_info = type_info("CStrError");
            unsigned case_index = 0;
            for (std::size_t i = 0; i < error_info.cases.size(); ++i) {
                if (error_info.cases[i].name == case_name) {
                    case_index = static_cast<unsigned>(i);
                }
            }
            return builder.CreateInsertValue(
                llvm::PoisonValue::get(abi_type("CStrError")),
                builder.getInt32(case_index), {0},
                temp_name("as_c_str.error"));
        };
        llvm::BasicBlock* interior_block =
            inline_block("as_c_str.interior_nul");
        llvm::BasicBlock* unterminated_block =
            inline_block("as_c_str.not_terminated");
        llvm::BasicBlock* ok_block = inline_block("as_c_str.ok");
        llvm::BasicBlock* join_block = inline_block("as_c_str.join");
        builder.CreateCondBr(has_interior, interior_block,
                             unterminated_block);
        builder.SetInsertPoint(interior_block);
        {
            const std::string payload_name =
                temp_name("as_c_str.fail.payload");
            values_by_identity[payload_name] =
                error_value("InteriorNul");
            construct_choice(
                result_slot, call.type, "Fail",
                {LirValue{payload_name, "CStrError", false}});
            values_by_identity.erase(payload_name);
        }
        builder.CreateBr(join_block);
        llvm::BasicBlock* fail_block =
            inline_block("as_c_str.fail");
        builder.SetInsertPoint(unterminated_block);
        builder.CreateCondBr(terminated, ok_block, fail_block);
        builder.SetInsertPoint(fail_block);
        {
            const std::string payload_name =
                temp_name("as_c_str.fail.payload");
            values_by_identity[payload_name] =
                error_value("NotTerminated");
            construct_choice(
                result_slot, call.type, "Fail",
                {LirValue{payload_name, "CStrError", false}});
            values_by_identity.erase(payload_name);
        }
        builder.CreateBr(join_block);
        builder.SetInsertPoint(ok_block);
        {
            const std::string payload_name =
                temp_name("as_c_str.ok.payload");
            values_by_identity[payload_name] = pointer;
            construct_choice(
                result_slot, call.type, "Ok",
                {LirValue{payload_name, "CStr", false}});
            values_by_identity.erase(payload_name);
        }
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        addresses_by_identity[*call.result] = result_slot;
        values_by_identity.erase(*call.result);
        return;
    }
    if (tag != "String.clone") {
        throw std::runtime_error(
            "internal compiler error: unsupported builtin reached native code generation: '" + tag + "'.");
    }
    if (!call.result.has_value()) {
        return;
    }
    llvm::Value* pointer = extract(receiver_value, 0, "string.ptr");
    llvm::Value* length = extract(receiver_value, 1, "string.len");
    llvm::Value* capacity = extract(receiver_value, 2, "string.clone.capacity");
    // Capacity + 1 allocation with ptr[len] == 0 (String
    // invariant; see copy_str_to_owned).
    llvm::Value* allocation = builder.CreateAdd(
        capacity, builder.getInt64(1),
        temp_name("string.clone.allocation"));
    llvm::Value* data = builder.CreateCall(
        module_builder.runtime_function("claw.runtime.string.alloc", pointer_type, {i64_type}),
        {allocation}, temp_name("string.clone.data"));
    builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.copy", void_type, {pointer_type, pointer_type, i64_type}),
        {data, pointer, length});
    llvm::Value* terminator = builder.CreateInBoundsGEP(
        llvm::Type::getInt8Ty(module_builder.context), data,
        {length}, temp_name("string.clone.terminator"));
    builder.CreateStore(builder.getInt8(0), terminator);
    values_by_identity[*call.result] = make_buffer(data, length, capacity, "string.clone");
    addresses_by_identity.erase(*call.result);
}


} // namespace claw::codegen::direct
