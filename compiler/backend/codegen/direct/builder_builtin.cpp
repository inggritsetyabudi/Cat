#include "backend/codegen/direct/builder_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <algorithm>
#include <cstddef>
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

void FunctionBuilder::build_builtin(const LirCallInst& call) {
    const std::string tag = call.builtinTag.value_or(tail_segment(call.callee));
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    const auto extract = [&](llvm::Value* aggregate, unsigned index, const char* prefix) {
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
        const std::size_t bytes =
            std::max<std::size_t>(call.args.size() * element.size_bytes, 1);
        llvm::Value* data = builder.CreateCall(
            module_builder.runtime_function("claw.runtime.string.alloc", pointer_type, {i64_type}),
            {builder.getInt64(bytes)}, temp_name("vec.literal.data"));
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            llvm::Value* operand = materialize_for(call.args[i], vec.element_type);
            llvm::Value* element_pointer = builder.CreateInBoundsGEP(
                abi_type(vec.element_type), data, {builder.getInt64(i)},
                temp_name("vec.literal.element.ptr"));
            store_to_align(element_pointer, vec.element_type, element.align_bytes, operand);
        }
        values_by_identity[*call.result] = make_buffer(
            data, builder.getInt64(call.args.size()),
            builder.getInt64(call.args.size()), "vec.literal");
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "String.from") {
        if (!call.result.has_value()) {
            return;
        }
        llvm::Value* source = materialize_value(call.args.front(), "Str");
        llvm::Value* pointer = extract(source, 0, "str.ptr");
        llvm::Value* length = extract(source, 1, "str.len");
        llvm::Value* is_empty =
            builder.CreateICmpEQ(length, builder.getInt64(0), temp_name("string.from.empty"));
        llvm::Value* capacity = builder.CreateSelect(
            is_empty, builder.getInt64(1), length, temp_name("string.from.capacity"));
        llvm::Value* data = builder.CreateCall(
            module_builder.runtime_function("claw.runtime.string.alloc", pointer_type, {i64_type}),
            {capacity}, temp_name("string.from.data"));
        builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.string.copy", void_type, {pointer_type, pointer_type, i64_type}),
            {data, pointer, length});
        values_by_identity[*call.result] = make_buffer(data, length, capacity, "string.from");
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Anchor.new") {
        if (!call.result.has_value()) {
            return;
        }
        const DirectTypeInfo anchor = type_info(call.type);
        const DirectTypeInfo payload = type_info(anchor.element_type);
        const std::size_t payload_bytes = std::max<std::size_t>(payload.size_bytes, 1);
        llvm::Value* cell = builder.CreateCall(
            module_builder.runtime_function("claw.runtime.anchor.alloc", pointer_type, {i64_type}),
            {builder.getInt64(payload_bytes)}, temp_name("anchor.alloc"));
        if (payload.size_bytes > 0 && payload.kind != DirectTypeKind::Unit) {
            llvm::Value* operand = materialize_for(call.args.front(), anchor.element_type);
            store_to_align(cell, anchor.element_type, payload.align_bytes, operand);
        }
        values_by_identity[*call.result] = cell;
        addresses_by_identity.erase(*call.result);
        return;
    }

if (tag == "Arena.new") {
        if (!call.result.has_value()) {
            return;
        }
        llvm::Value* handle = builder.CreateCall(
            module_builder.runtime_function("claw.runtime.arena.new", pointer_type, {}),
            {}, temp_name("arena.new"));
        values_by_identity[*call.result] = handle;
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Arena.alloc" || tag == "Arena.reset") {
        const LirValue& arena_receiver = *call.builtinReceiver;
        llvm::Value* handle = materialize_value(arena_receiver, arena_receiver.type);
        if (tag == "Arena.reset") {
            builder.CreateCall(
                module_builder.runtime_function(
                    "claw.runtime.arena.reset", void_type, {pointer_type}),
                {handle});
            return;
        }
        const DirectTypeInfo payload = type_info(call.args.front().type);
        const std::size_t payload_bytes = std::max<std::size_t>(payload.size_bytes, 1);
        const std::size_t align_bytes = std::max<std::size_t>(payload.align_bytes, 1);
        llvm::Value* cell = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.arena.alloc", pointer_type,
                {pointer_type, i64_type, i64_type}),
            {handle, builder.getInt64(payload_bytes), builder.getInt64(align_bytes)},
            temp_name("arena.alloc"));
        if (payload.size_bytes > 0 && payload.kind != DirectTypeKind::Unit) {
            llvm::Value* operand = materialize_for(call.args.front(), payload.normalized);
            store_to_align(cell, payload.normalized, payload.align_bytes, operand);
        }
        if (call.result.has_value()) {
            addresses_by_identity[*call.result] = cell;
            values_by_identity.erase(*call.result);
        }
        return;
    }

    const LirValue& receiver = *call.builtinReceiver;
    if (tag == "Array.span") {
        if (!call.result.has_value()) {
            return;
        }
        const DirectTypeInfo array =
            type_info(strip_direct_ref(normalize_direct_type(receiver.type)));
        llvm::Value* owner_address = materialize_address(receiver, receiver.type);
        llvm::Value* base = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.slice_type), owner_address, {0},
            temp_name("array.span.base"));
        values_by_identity[*call.result] = builder.CreateInsertValue(
            base, builder.getInt64(array.array_length), {1},
            sanitize_local_name(*call.result));
        addresses_by_identity.erase(*call.result);
        return;
    }
    if (tag == "Vec.span") {
        if (!call.result.has_value()) {
            return;
        }
        llvm::Value* vec_value = materialize_value(receiver, receiver.type);
        llvm::Value* pointer = extract(vec_value, 0, "vec.ptr");
        llvm::Value* length = extract(vec_value, 1, "vec.len");
        llvm::Value* base = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.slice_type), pointer, {0},
            temp_name("vec.span.base"));
        values_by_identity[*call.result] = builder.CreateInsertValue(
            base, length, {1}, sanitize_local_name(*call.result));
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
    if (tag == "Str.byte_at" || tag == "byte_at" || tag == "Str.first_byte" ||
        tag == "first_byte" || tag == "Str.last_byte" || tag == "last_byte") {
        if (!call.result.has_value()) {
            return;
        }
        llvm::Value* pointer = extract(receiver_value, 0, "str.ptr");
        llvm::Value* element_pointer = pointer;
        if (tag == "Str.byte_at" || tag == "byte_at") {
            llvm::Value* index_value = materialize_for(call.args.front(), "USize");
            element_pointer = builder.CreateInBoundsGEP(
                llvm::Type::getInt8Ty(module_builder.context), pointer, {index_value},
                temp_name("text.byte_at.ptr"));
        } else if (tag == "Str.last_byte" || tag == "last_byte") {
            llvm::Value* length = extract(receiver_value, 1, "str.len");
            llvm::Value* index_value =
                builder.CreateSub(length, builder.getInt64(1), temp_name("text.last_byte.index"));
            element_pointer = builder.CreateInBoundsGEP(
                llvm::Type::getInt8Ty(module_builder.context), pointer, {index_value},
                temp_name("text.last_byte.ptr"));
        }
        llvm::LoadInst* byte = builder.CreateLoad(
            llvm::Type::getInt8Ty(module_builder.context), element_pointer,
            sanitize_local_name(*call.result));
        byte->setAlignment(llvm::Align(1));
        values_by_identity[*call.result] = byte;
        addresses_by_identity.erase(*call.result);
        return;
    }
    const std::string method = tail_segment(tag);
    if (method == "len" || method == "is_empty" || method == "capacity") {
        // Str/Span are slices {ptr,len}; String is a buffer {ptr,len,cap}.
        // The length/capacity fields are byte counts, exactly as the
        // text emitter extracts them.
        const unsigned field = method == "capacity" ? 2 : 1;
        llvm::Value* field_value = extract(
            receiver_value, field, method == "capacity" ? "string.cap" : "builtin.len");
        if (!call.result.has_value()) {
            return;
        }
        llvm::Value* result = method == "is_empty"
            ? builder.CreateICmpEQ(
                  field_value, builder.getInt64(0), sanitize_local_name(*call.result))
            : builder.CreateAdd(
                  builder.getInt64(0), field_value, sanitize_local_name(*call.result));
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
    if (tag == "String.as_str") {
        if (!call.result.has_value()) {
            return;
        }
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
    llvm::Value* data = builder.CreateCall(
        module_builder.runtime_function("claw.runtime.string.alloc", pointer_type, {i64_type}),
        {capacity}, temp_name("string.clone.data"));
    builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.copy", void_type, {pointer_type, pointer_type, i64_type}),
        {data, pointer, length});
    values_by_identity[*call.result] = make_buffer(data, length, capacity, "string.clone");
    addresses_by_identity.erase(*call.result);
}


} // namespace claw::codegen::direct
