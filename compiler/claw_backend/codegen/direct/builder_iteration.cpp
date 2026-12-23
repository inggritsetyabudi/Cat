#include "claw_backend/codegen/direct/builder_internal.h"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <stdexcept>

namespace claw::codegen::direct {
namespace {

bool iterable_is_range(FunctionBuilder& builder, const LirValue& iterable) {
    const std::string stripped = strip_direct_ref(normalize_direct_type(iterable.type));
    return builder.type_info(stripped).kind == DirectTypeKind::Range;
}

std::string iterable_element(FunctionBuilder& builder, const LirValue& iterable) {
    const std::string stripped = strip_direct_ref(normalize_direct_type(iterable.type));
    const DirectTypeInfo info = builder.type_info(stripped);
    return info.kind == DirectTypeKind::Str ? "UInt8" : info.element_type;
}

} // namespace

IteratorState& FunctionBuilder::ensure_iterator_state(
    std::string_view state_key, std::string_view item_name, std::string_view index_name,
    std::string_view item_type, bool is_range) {
    const std::string key(state_key);
    if (const auto found = iterator_states.find(key); found != iterator_states.end()) {
        return found->second;
    }
    IteratorState state;
    state.is_range = is_range;
    state.item_align = type_info(item_type).align_bytes;
    const std::string prefix = is_range ? ".range." : ".iter.";
    state.index_slot = create_entry_alloca(
        builder.getInt64Ty(), 8, temp_name(std::string(item_name) + prefix + "index.addr"));
    state.item_slot = create_entry_alloca(
        abi_type(item_type), state.item_align,
        temp_name(std::string(item_name) + prefix + "item.addr"));
    if (is_range) {
        state.range_current_slot = create_entry_alloca(
            abi_type(item_type), state.item_align,
            temp_name(std::string(item_name) + ".range.current.addr"));
        state.range_end_slot = create_entry_alloca(
            abi_type(item_type), state.item_align,
            temp_name(std::string(item_name) + ".range.end.addr"));
        state.range_inclusive_slot = create_entry_alloca(
            builder.getInt1Ty(), 1,
            temp_name(std::string(item_name) + ".range.inclusive.addr"));
        state.range_finished_slot = create_entry_alloca(
            builder.getInt1Ty(), 1,
            temp_name(std::string(item_name) + ".range.finished.addr"));
    }
    if (!index_name.empty()) {
        state.visible_index_slot = create_entry_alloca(
            builder.getInt64Ty(), 8,
            temp_name(std::string(index_name) + prefix + "visible_index.addr"));
    }
    // Constant entry initialization, mirroring the text emitter; the
    // scan_init store at the scan site is what resets state on re-entry.
    llvm::BasicBlock& entry = llvm_function->getEntryBlock();
    auto insert_point = entry.begin();
    while (insert_point != entry.end() && llvm::isa<llvm::AllocaInst>(*insert_point)) {
        ++insert_point;
    }
    llvm::IRBuilder<llvm::NoFolder> entry_builder(module_builder.context);
    entry_builder.SetInsertPoint(&entry, insert_point);
    const auto store_zero = [&](llvm::Value* slot, llvm::Value* value, std::size_t align) {
        llvm::StoreInst* store = entry_builder.CreateStore(value, slot);
        store->setAlignment(llvm::Align(align));
    };
    store_zero(state.index_slot, builder.getInt64(0), 8);
    if (is_range) {
        store_zero(state.range_finished_slot, builder.getFalse(), 1);
    } else if (state.visible_index_slot != nullptr) {
        store_zero(state.visible_index_slot, builder.getInt64(0), 8);
    }
    const auto [inserted, _] = iterator_states.emplace(key, state);
    return inserted->second;
}

void FunctionBuilder::build_scan_init(const LirScanInitInst& init) {
    const bool is_range = iterable_is_range(*this, init.iterable);
    IteratorState& state = ensure_iterator_state(
        init.stateKey, init.itemName, init.indexName, init.itemType, is_range);
    if (!is_range) {
        // Array/Span/Str scans reset their index on every entry; the item
        // and visible-index slots are rewritten before the body reads them.
        store_to_align(state.index_slot, "USize", 8, builder.getInt64(0));
        if (state.visible_index_slot != nullptr) {
            store_to_align(state.visible_index_slot, "USize", 8, builder.getInt64(0));
        }
        return;
    }
    llvm::Value* range = materialize_value(init.iterable, init.iterable.type);
    llvm::Value* start = builder.CreateExtractValue(range, {0}, temp_name("range.scan.start"));
    llvm::Value* end = builder.CreateExtractValue(range, {1}, temp_name("range.scan.end"));
    llvm::Value* inclusive =
        builder.CreateExtractValue(range, {2}, temp_name("range.scan.inclusive"));
    store_to_align(state.range_current_slot, init.itemType, state.item_align, start);
    store_to_align(state.range_end_slot, init.itemType, state.item_align, end);
    store_to_align(state.range_inclusive_slot, "Bool", 1, inclusive);
    store_to_align(state.index_slot, "USize", 8, builder.getInt64(0));
    store_to_align(state.range_finished_slot, "Bool", 1, builder.getFalse());
}

void FunctionBuilder::materialize_iter_binding(const PendingIterBinding& binding) {
    const bool is_range = iterable_is_range(*this, binding.iterable);
    IteratorState& state = ensure_iterator_state(
        binding.state_key, binding.item_name, binding.index_name, binding.item_type, is_range);
    const std::string item_identity =
        binding_identity(binding.item_binding_key, binding.item_name);
    const std::string index_identity = binding.index_name.empty()
        ? std::string()
        : binding_identity(binding.index_binding_key, binding.index_name);
    set_drop_flag(item_identity, true);
    if (is_range) {
        addresses_by_identity[item_identity] = state.item_slot;
        values_by_identity.erase(item_identity);
        if (!index_identity.empty()) {
            addresses_by_identity[index_identity] = state.visible_index_slot;
            values_by_identity.erase(index_identity);
        }
        return;
    }
    const std::string stripped = strip_direct_ref(normalize_direct_type(binding.iterable.type));
    const DirectTypeInfo iterable_info = type_info(stripped);
    const std::size_t item_align = type_info(binding.item_type).align_bytes;
    llvm::Value* index = load_from_align(
        state.index_slot, "USize", 8, temp_name("iter.index"));
    llvm::Value* element_pointer = nullptr;
    if (iterable_info.kind == DirectTypeKind::Array) {
        llvm::Value* array_address = materialize_address(binding.iterable, binding.iterable.type);
        if (state.visible_index_slot != nullptr) {
            store_to_align(state.visible_index_slot, "USize", 8, index);
        }
        element_pointer = builder.CreateInBoundsGEP(
            abi_type(stripped), array_address, {builder.getInt64(0), index},
            temp_name("array.iter.item.ptr"));
    } else {
        llvm::Value* iterable = materialize_value(binding.iterable, binding.iterable.type);
        llvm::Value* pointer =
            builder.CreateExtractValue(iterable, {0}, temp_name("str.ptr"));
        element_pointer = builder.CreateInBoundsGEP(
            slot_abi_type(binding.item_type), pointer, {index},
            temp_name("iter.item.ptr"));
    }
    // An owned element binds as `ref T` (PRD section 22 point 5):
    // the item identity holds the element address inside the
    // owner, never a shallow copy that could drop twice. Plain
    // elements keep the by-value item slot.
    const bool ref_item =
        is_direct_ref_type(normalize_direct_type(binding.item_type));
    if (!ref_item) {
        llvm::Value* item = load_from_align(
            element_pointer, binding.item_type, item_align, temp_name("iter.item"));
        store_to_align(state.item_slot, binding.item_type, item_align, item);
    }
    llvm::Value* next_index =
        builder.CreateAdd(index, builder.getInt64(1), temp_name("iter.next.index"));
    store_to_align(state.index_slot, "USize", 8, next_index);
    addresses_by_identity[item_identity] =
        ref_item ? element_pointer : state.item_slot;
    values_by_identity.erase(item_identity);
    if (!index_identity.empty() && state.visible_index_slot != nullptr) {
        addresses_by_identity[index_identity] = state.visible_index_slot;
        values_by_identity.erase(index_identity);
    }
}

void FunctionBuilder::build_iter_next(const LirIterNextInst& iter, std::string_view header_label) {
    const std::string state_key = std::string(header_label) + "::" + iter.itemName;
    const bool is_range = iterable_is_range(*this, iter.iterable);
    IteratorState& state = ensure_iterator_state(
        state_key, iter.itemName, iter.indexName, iter.itemType, is_range);
    llvm::BasicBlock* body_block = blocks_by_label.at(iter.bodyLabel);
    llvm::BasicBlock* exit_block = blocks_by_label.at(iter.exitLabel);
    if (is_range) {
        llvm::Value* current = load_from_align(
            state.range_current_slot, iter.itemType, state.item_align,
            temp_name("range.scan.current"));
        llvm::Value* end = load_from_align(
            state.range_end_slot, iter.itemType, state.item_align, temp_name("range.scan.end"));
        llvm::Value* inclusive = load_from_align(
            state.range_inclusive_slot, "Bool", 1, temp_name("range.scan.inclusive"));
        llvm::Value* finished = load_from_align(
            state.range_finished_slot, "Bool", 1, temp_name("range.scan.finished"));
        llvm::Value* index = load_from_align(
            state.index_slot, "USize", 8, temp_name("range.scan.index"));
        // Char compares signed in the emitter (values stay below 2^21).
        const bool is_unsigned = is_unsigned_direct_integer_type(iter.itemType);
        llvm::Value* exclusive_bound = is_unsigned
            ? builder.CreateICmpULT(current, end, temp_name("range.scan.exclusive_bound"))
            : builder.CreateICmpSLT(current, end, temp_name("range.scan.exclusive_bound"));
        llvm::Value* inclusive_bound = is_unsigned
            ? builder.CreateICmpULE(current, end, temp_name("range.scan.inclusive_bound"))
            : builder.CreateICmpSLE(current, end, temp_name("range.scan.inclusive_bound"));
        llvm::Value* within = builder.CreateSelect(
            inclusive, inclusive_bound, exclusive_bound, temp_name("range.scan.within_bound"));
        llvm::Value* active = builder.CreateICmpEQ(
            finished, builder.getFalse(), temp_name("range.scan.active"));
        llvm::Value* has_item =
            builder.CreateAnd(active, within, temp_name("range.scan.has_item"));
        llvm::BasicBlock* prepare_block = inline_block("range.scan.prepare");
        llvm::BasicBlock* final_block = inline_block("range.scan.final");
        llvm::BasicBlock* advance_block = inline_block("range.scan.advance");
        builder.CreateCondBr(has_item, prepare_block, exit_block);
        builder.SetInsertPoint(prepare_block);
        store_to_align(state.item_slot, iter.itemType, state.item_align, current);
        if (!iter.indexName.empty()) {
            store_to_align(state.visible_index_slot, "USize", 8, index);
        }
        llvm::Value* at_end =
            builder.CreateICmpEQ(current, end, temp_name("range.scan.at_end"));
        llvm::Value* final_inclusive =
            builder.CreateAnd(inclusive, at_end, temp_name("range.scan.final_inclusive"));
        builder.CreateCondBr(final_inclusive, final_block, advance_block);
        builder.SetInsertPoint(final_block);
        store_to_align(state.range_finished_slot, "Bool", 1, builder.getTrue());
        builder.CreateBr(body_block);
        builder.SetInsertPoint(advance_block);
        llvm::Value* next_current = nullptr;
        if (iter.itemType == "Char") {
            llvm::Value* incremented =
                builder.CreateAdd(current, builder.getInt32(1), temp_name("range.scan.next_current"));
            llvm::Value* after_pre_surrogate = builder.CreateICmpEQ(
                current, builder.getInt32(55295), temp_name("range.scan.after_last_pre_surrogate"));
            next_current = builder.CreateSelect(
                after_pre_surrogate, builder.getInt32(57344), incremented,
                temp_name("range.scan.next_scalar"));
        } else {
            next_current = builder.CreateAdd(
                current,
                llvm::ConstantInt::get(llvm_type(iter.itemType), 1),
                temp_name("range.scan.next_current"));
        }
        store_to_align(state.range_current_slot, iter.itemType, state.item_align, next_current);
        llvm::Value* next_index =
            builder.CreateAdd(index, builder.getInt64(1), temp_name("range.scan.next_index"));
        store_to_align(state.index_slot, "USize", 8, next_index);
        builder.CreateBr(body_block);
        return;
    }
    const std::string stripped = strip_direct_ref(normalize_direct_type(iter.iterable.type));
    const DirectTypeInfo iterable_info = type_info(stripped);
    llvm::Value* length = nullptr;
    if (iterable_info.kind == DirectTypeKind::Array) {
        length = builder.getInt64(iterable_info.array_length);
    } else {
        llvm::Value* iterable = materialize_value(iter.iterable, iter.iterable.type);
        length = builder.CreateExtractValue(iterable, {1}, temp_name("str.len"));
    }
    llvm::Value* index = load_from_align(state.index_slot, "USize", 8, temp_name("iter.index"));
    llvm::Value* has_item = builder.CreateICmpULT(index, length, temp_name("iter.has_item"));
    builder.CreateCondBr(has_item, body_block, exit_block);
}

llvm::Value* FunctionBuilder::index_address(
    const LirValue& object, const LirValue& index, std::string_view element_type) {
    const std::string stripped = strip_direct_ref(normalize_direct_type(object.type));
    const DirectTypeInfo object_info = type_info(stripped);
    // Named bounds defect: the fail block calls the runtime
    // defect function with the index and length already
    // materialized for the compare (no success-path cost), which
    // prints "fatal: index out of bounds: ..." and aborts in
    // every mode, like integer overflow.
    const auto trap_branch = [&](llvm::Value* in_bounds, llvm::Value* index_value,
                                 llvm::Value* length) {
        llvm::BasicBlock* fail_block = inline_block("index.bounds_fail");
        llvm::BasicBlock* ok_block = inline_block("index.bounds_ok");
        builder.CreateCondBr(in_bounds, ok_block, fail_block);
        builder.SetInsertPoint(fail_block);
        emit_defect_call(
            module_builder.index_out_of_bounds_function(), {index_value, length});
        builder.SetInsertPoint(ok_block);
    };
    if (object_info.kind == DirectTypeKind::Array) {
        llvm::Value* object_address = materialize_address(object, object.type);
        llvm::Value* index_value = materialize_for(index, "USize");
        llvm::Value* length = builder.getInt64(object_info.array_length);
        llvm::Value* in_bounds = builder.CreateICmpULT(
            index_value, length, temp_name("array.index.in_bounds"));
        trap_branch(in_bounds, index_value, length);
        return builder.CreateInBoundsGEP(
            abi_type(stripped), object_address, {builder.getInt64(0), index_value},
            temp_name("array.index.element_ptr"));
    }
    llvm::Value* object_value = materialize_value(object, object.type);
    llvm::Value* length = builder.CreateExtractValue(object_value, {1}, temp_name("str.len"));
    llvm::Value* index_value = materialize_for(index, "USize");
    llvm::Value* in_bounds =
        builder.CreateICmpULT(index_value, length, temp_name("index.in_bounds"));
    trap_branch(in_bounds, index_value, length);
    llvm::Value* pointer = builder.CreateExtractValue(object_value, {0}, temp_name("str.ptr"));
    return builder.CreateInBoundsGEP(
        slot_abi_type(element_type), pointer, {index_value},
        temp_name("index.element_ptr"));
}

void FunctionBuilder::build_index(const LirIndexInst& index) {
    const std::string element = iterable_element(*this, index.object);
    llvm::Value* pointer = index_address(index.object, index.index, element);
    if (index.address ||
        type_info(strip_direct_ref(normalize_direct_type(element))).kind ==
            DirectTypeKind::Array) {
        // Place address, or a nested Array element: the identity
        // holds the element address inside the owner, so a further
        // index store (nested[0][1] = ...) reaches the owner and
        // materializing the value loads the row. Admission only
        // lets stores through when the object is a real place.
        addresses_by_identity[index.result] = pointer;
        values_by_identity.erase(index.result);
        return;
    }
    llvm::Value* result = load_from_align(
        pointer, element, type_info(element).align_bytes, sanitize_local_name(index.result));
    values_by_identity[index.result] = result;
    addresses_by_identity.erase(index.result);
}

void FunctionBuilder::build_store_index(const LirStoreIndexInst& store) {
    const std::string element = iterable_element(*this, store.object);
    // Bounds check first (an out-of-range index traps before any
    // drop), then materialize the new value, then drop the old
    // owned element exactly once before the store. Plain scalar
    // and Id[T] elements carry no drop glue.
    llvm::Value* pointer = index_address(store.object, store.index, element);
    llvm::Value* operand = materialize_for(store.value, element);
    if (type_info(element).owned_drop) {
        emit_owned_drop(element, pointer);
    }
    store_to_align(pointer, element, type_info(element).align_bytes, operand);
}

void FunctionBuilder::build_bounds_check(const LirBoundsCheckInst& check) {
    const LirValue& receiver = *check.receiver;
    if (check.kind == "replace") {
        // replace(index, value): index < length, checked in every
        // mode; the fail block calls the named index defect with
        // the stashed index and length. Array length is static,
        // Vec length is header field {1}.
        const DirectTypeInfo owner_info =
            type_info(strip_direct_ref(normalize_direct_type(receiver.type)));
        llvm::Value* length = nullptr;
        if (owner_info.kind == DirectTypeKind::Array) {
            length = builder.getInt64(owner_info.array_length);
        } else {
            llvm::Value* receiver_value = materialize_value(receiver, receiver.type);
            length = builder.CreateExtractValue(receiver_value, {1}, temp_name("vec.len"));
        }
        llvm::Value* index_value = materialize_for(check.args[0], "USize");
        defect_calls_by_label[check.failLabel] = PendingDefectCall{
            module_builder.index_out_of_bounds_function(), {index_value, length}};
        llvm::Value* in_bounds = builder.CreateICmpULT(
            index_value, length, temp_name("bounds.replace.in_bounds"));
        llvm::BasicBlock* fail_block = blocks_by_label.at(check.failLabel);
        llvm::BasicBlock* continue_block = inline_block("bounds.ok");
        builder.CreateCondBr(in_bounds, continue_block, fail_block);
        builder.SetInsertPoint(continue_block);
        return;
    }
    if (check.kind == "span") {
        // span(a, b): a <= b <= owner length, checked in every
        // mode; the fail block calls the named span defect with
        // the stashed start, end and length.
        const DirectTypeInfo owner_info =
            type_info(strip_direct_ref(normalize_direct_type(receiver.type)));
        llvm::Value* length = nullptr;
        if (owner_info.kind == DirectTypeKind::Array) {
            length = builder.getInt64(owner_info.array_length);
        } else {
            llvm::Value* receiver_value = materialize_value(receiver, receiver.type);
            length = builder.CreateExtractValue(receiver_value, {1}, temp_name("vec.len"));
        }
        llvm::Value* start_value = materialize_for(check.args[0], "USize");
        llvm::Value* end_value = materialize_for(check.args[1], "USize");
        defect_calls_by_label[check.failLabel] = PendingDefectCall{
            module_builder.span_out_of_bounds_function(),
            {start_value, end_value, length}};
        llvm::Value* ordered =
            builder.CreateICmpULE(start_value, end_value, temp_name("bounds.span.ordered"));
        llvm::Value* within =
            builder.CreateICmpULE(end_value, length, temp_name("bounds.span.within"));
        llvm::Value* in_range =
            builder.CreateAnd(ordered, within, temp_name("bounds.span.valid"));
        llvm::BasicBlock* fail_block = blocks_by_label.at(check.failLabel);
        llvm::BasicBlock* continue_block = inline_block("bounds.ok");
        builder.CreateCondBr(in_range, continue_block, fail_block);
        builder.SetInsertPoint(continue_block);
        return;
    }
    llvm::Value* receiver_value = materialize_value(receiver, receiver.type);
    llvm::Value* length = builder.CreateExtractValue(receiver_value, {1}, temp_name("str.len"));
    llvm::BasicBlock* fail_block = blocks_by_label.at(check.failLabel);
    llvm::BasicBlock* continue_block = inline_block("bounds.ok");
    // slice: start <= length, then count <= length - start. The
    // fail block calls the named slice defect with the stashed
    // start, count and length.
    llvm::Value* start_value = materialize_for(check.args[0], "USize");
    llvm::Value* count_value = materialize_for(check.args[1], "USize");
    defect_calls_by_label[check.failLabel] = PendingDefectCall{
        module_builder.slice_out_of_bounds_function(),
        {start_value, count_value, length}};
    llvm::Value* start_ok =
        builder.CreateICmpULE(start_value, length, temp_name("bounds.slice.start"));
    llvm::BasicBlock* start_ok_block = inline_block("bounds.slice.start_ok");
    builder.CreateCondBr(start_ok, start_ok_block, fail_block);
    builder.SetInsertPoint(start_ok_block);
    llvm::Value* remaining =
        builder.CreateSub(length, start_value, temp_name("bounds.slice.remaining"));
    llvm::Value* count_ok =
        builder.CreateICmpULE(count_value, remaining, temp_name("bounds.slice.count"));
    builder.CreateCondBr(count_ok, continue_block, fail_block);
    builder.SetInsertPoint(continue_block);
}

DirectFieldInfo FunctionBuilder::field_info_for(
    const DirectTypeInfo& aggregate, std::string_view field) {
    if (aggregate.kind == DirectTypeKind::Array) {
        std::size_t index = 0;
        for (const char c : field) {
            index = index * 10 + static_cast<unsigned>(c - '0');
        }
        // Stride from the resolved element type, matching the
        // Array layout in admission_types at every native width.
        const DirectTypeInfo element = type_info(aggregate.element_type);
        return DirectFieldInfo{
            std::string(field), aggregate.element_type,
            index * direct_slot_stride(element), element.size_bytes,
            element.align_bytes};
    }
    for (const DirectFieldInfo& item : aggregate.fields) {
        if (item.name == field) {
            return item;
        }
    }
    throw std::runtime_error(
        "LLVM direct builder could not resolve field '" + std::string(field) +
        "' on type '" + aggregate.normalized + "'.");
}

} // namespace claw::codegen::direct
