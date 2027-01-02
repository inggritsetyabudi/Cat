#include "claw_backend/codegen/direct/builder_internal.h"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <utility>

namespace claw::codegen::direct {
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

const DirectCaseInfo& find_case(const DirectTypeInfo& choice, std::string_view variant) {
    for (const DirectCaseInfo& item : choice.cases) {
        if (same_identifier(item.name, variant)) {
            return item;
        }
    }
    throw std::runtime_error(
        "LLVM direct builder could not resolve choice variant '" + std::string(variant) +
        "' on type '" + choice.normalized + "'.");
}

std::size_t case_index(const DirectTypeInfo& choice, const DirectCaseInfo& item) {
    return static_cast<std::size_t>(&item - choice.cases.data());
}

} // namespace

llvm::Value* FunctionBuilder::field_address(const LirValue& object, std::string_view field) {
    const std::string stripped = strip_direct_ref(normalize_direct_type(object.type));
    const DirectTypeInfo aggregate = type_info(stripped);
    llvm::Value* object_address = materialize_address(object, object.type);
    if (aggregate.kind == DirectTypeKind::Array) {
        std::size_t index = 0;
        for (const char c : field) {
            index = index * 10 + static_cast<unsigned>(c - '0');
        }
        return builder.CreateInBoundsGEP(
            abi_type(stripped), object_address,
            {builder.getInt64(0), builder.getInt64(index)}, temp_name("field.ptr"));
    }
    std::size_t index = aggregate.fields.size();
    for (std::size_t i = 0; i < aggregate.fields.size(); ++i) {
        if (aggregate.fields[i].name == field) {
            index = i;
            break;
        }
    }
    if (index == aggregate.fields.size()) {
        throw std::runtime_error(
            "LLVM direct builder could not resolve field '" + std::string(field) +
            "' on type '" + object.type + "'.");
    }
    return builder.CreateInBoundsGEP(
        abi_type(stripped), object_address,
        {builder.getInt32(0), builder.getInt32(static_cast<unsigned>(index))},
        temp_name("field.ptr"));
}

void FunctionBuilder::build_field(const LirFieldInst& field) {
    const std::string stripped = strip_direct_ref(normalize_direct_type(field.object.type));
    const DirectTypeInfo aggregate = type_info(stripped);
    const DirectFieldInfo info = field_info_for(aggregate, field.field);
    llvm::Value* address = field_address(field.object, field.field);
    if (field.address ||
        is_direct_ref_type(normalize_direct_type(field.type)) ||
        type_info(strip_direct_ref(normalize_direct_type(field.type))).kind ==
            DirectTypeKind::Array) {
        // Place address, a borrowed projection (value.inner
        // through a ref Outer, typed ref Pair), or an Array field:
        // the result identity holds the field address inside the
        // owner; materializing it loads the inner type, and a
        // further nested read (value.inner.left) or an index store
        // (box.values[0] = ...) addresses the owner's storage
        // instead of a detached copy. Admission only lets stores
        // through when the object is a real place.
        addresses_by_identity[field.result] = address;
        values_by_identity.erase(field.result);
        return;
    }
    llvm::Value* result = load_from_align(
        address, field.type, info.align_bytes, sanitize_local_name(field.result));
    values_by_identity[field.result] = result;
    addresses_by_identity.erase(field.result);
}

void FunctionBuilder::build_store_field(const LirStoreFieldInst& store) {
    const std::string stripped = strip_direct_ref(normalize_direct_type(store.object.type));
    const DirectTypeInfo aggregate = type_info(stripped);
    const DirectFieldInfo info = field_info_for(aggregate, store.field);
    llvm::Value* address = field_address(store.object, store.field);
    llvm::Value* operand = materialize_for(store.value, info.type);
    const std::string identity = binding_identity(store.object.bindingKey, store.object.text);
    const bool first_initialization = uninitialized_owned_aggregates.contains(identity);
    if (!first_initialization && type_info(store.value.type).owned_drop) {
        emit_owned_drop(store.value.type, address);
    }
    store_to_align(address, info.type, info.align_bytes, operand);
    if (first_initialization) {
        auto& initialized = initialized_fields[identity];
        initialized.insert(store.field);
        // Array literal elements are numeric fields with no fields
        // list; the element count is the completion bound, so a
        // later field store drops the old value instead of treating
        // the array as still uninitialized.
        const std::size_t field_count = aggregate.kind == DirectTypeKind::Array
            ? aggregate.array_length
            : aggregate.fields.size();
        if (field_count != 0 && initialized.size() >= field_count) {
            uninitialized_owned_aggregates.erase(identity);
            initialized_fields.erase(identity);
        }
    }
}

void FunctionBuilder::construct_choice(
    llvm::Value* address, std::string_view type_text, std::string_view variant_name,
    const std::vector<LirValue>& payloads) {
    const DirectTypeInfo choice =
        type_info(strip_direct_ref(normalize_direct_type(type_text)));
    const DirectCaseInfo& item = find_case(choice, variant_name);
    llvm::Type* struct_type = abi_type(type_text);
    llvm::StoreInst* zero = builder.CreateStore(
        llvm::Constant::getNullValue(struct_type), address);
    zero->setAlignment(llvm::Align(choice.align_bytes));
    llvm::Value* tag_ptr = builder.CreateInBoundsGEP(
        struct_type, address, {builder.getInt32(0), builder.getInt32(0)},
        temp_name("choice.tag.ptr"));
    llvm::StoreInst* tag_store = builder.CreateStore(
        builder.getInt32(static_cast<unsigned>(case_index(choice, item))), tag_ptr);
    tag_store->setAlignment(llvm::Align(choice.tag_size_bytes));
    if (payloads.empty() || choice.payload_size_bytes == 0) {
        // No payload storage: every payload is zero-size (Unit
        // or a zero-size shape), so the tag is the whole value
        // and no payload byte is stored.
        return;
    }
    const std::size_t padding = choice.payload_offset_bytes > choice.tag_size_bytes
        ? choice.payload_offset_bytes - choice.tag_size_bytes
        : 0;
    const unsigned payload_index = padding > 0 ? 2 : 1;
    llvm::Value* payload_slot = builder.CreateInBoundsGEP(
        struct_type, address, {builder.getInt32(0), builder.getInt32(payload_index)},
        temp_name("choice.payload.slot"));
    auto* payload_array = llvm::ArrayType::get(
        llvm::Type::getInt8Ty(module_builder.context), choice.payload_size_bytes);
    llvm::Value* payload_base = builder.CreateInBoundsGEP(
        payload_array, payload_slot, {builder.getInt32(0), builder.getInt64(0)},
        temp_name("choice.payload.base"));
    for (std::size_t i = 0; i < payloads.size(); ++i) {
        const DirectFieldInfo& field = item.payload_fields[i];
        llvm::Value* field_ptr = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), payload_base,
            {builder.getInt64(field.offset_bytes)}, temp_name("choice.payload.field.ptr"));
        if (is_direct_ref_type(field.type)) {
            // Borrow payload: store the owner's address, not a copy.
            llvm::Value* owner = materialize_address(
                payloads[i], strip_direct_ref(field.type));
            store_to_align(field_ptr, field.type, field.align_bytes, owner);
            continue;
        }
        llvm::Value* operand = materialize_for(payloads[i], field.type);
        store_to_align(field_ptr, field.type, field.align_bytes, operand);
    }
}

void FunctionBuilder::build_choice_make(const LirChoiceMakeInst& make) {
    const DirectTypeInfo choice = type_info(make.type);
    llvm::Value* address = create_entry_alloca(
        abi_type(make.type), choice.align_bytes,
        temp_name(sanitize_local_name(make.result) + ".choice.addr"));
    construct_choice(address, make.type, make.variantName, make.payloads);
    addresses_by_identity[make.result] = address;
    values_by_identity.erase(make.result);
}

void FunctionBuilder::materialize_binding(const PendingBinding& binding) {
    if (binding.binding_names.empty()) {
        return;
    }
    // A payload binding materializes with a value present.
    for (std::size_t i = 0; i < binding.binding_names.size(); ++i) {
        set_drop_flag(
            binding_identity(
                i < binding.binding_keys.size() ? binding.binding_keys[i] : "",
                binding.binding_names[i]),
            true);
    }
    const DirectTypeInfo choice =
        type_info(strip_direct_ref(normalize_direct_type(binding.source.type)));
    const DirectCaseInfo& item = find_case(choice, binding.variant_name);
    if (choice.payload_size_bytes == 0) {
        // Zero-size payloads (Unit): the binding is the one Unit
        // value; there is no payload slot to load from. A
        // borrowed zero-size payload still binds by address (a
        // zero-size slot), so `ref Empty` uses reach a place.
        for (std::size_t i = 0; i < binding.binding_names.size(); ++i) {
            const std::string identity = binding_identity(
                i < binding.binding_keys.size() ? binding.binding_keys[i] : "",
                binding.binding_names[i]);
            const bool borrowed =
                i < binding.binding_borrowed.size() &&
                binding.binding_borrowed[i];
            if (borrowed && i < item.payload_fields.size()) {
                const DirectFieldInfo& field = item.payload_fields[i];
                addresses_by_identity[identity] = create_entry_alloca(
                    abi_type(field.type), field.align_bytes,
                    temp_name("choice.payload.borrowed.zero.addr"));
                values_by_identity.erase(identity);
                object_types_by_identity[identity] =
                    is_direct_ref_type(normalize_direct_type(field.type))
                        ? field.type
                        : "ref " + field.type;
                continue;
            }
            values_by_identity[identity] =
                llvm::Constant::getNullValue(abi_type("Unit"));
            addresses_by_identity.erase(identity);
        }
        return;
    }
    // A borrowed scrutinee names the owner's storage: extract
    // payloads from that address directly, so a `ref payload`
    // binding points into the owner (and a plain payload copy
    // loads the live value). An owned scrutinee keeps the
    // snapshot-copy extraction: the pick consumed it and the
    // payload binding owns the extracted value.
    llvm::Value* address = nullptr;
    if (is_direct_ref_type(normalize_direct_type(binding.source.type))) {
        address = materialize_address(
            binding.source,
            strip_direct_ref(normalize_direct_type(binding.source.type)));
    } else {
        llvm::Value* source =
            materialize_value(binding.source, binding.source.type);
        address = create_entry_alloca(
            abi_type(binding.source.type), choice.align_bytes,
            temp_name("choice.case.addr"));
        store_to_align(address, binding.source.type, choice.align_bytes, source);
    }
    const std::size_t padding = choice.payload_offset_bytes > choice.tag_size_bytes
        ? choice.payload_offset_bytes - choice.tag_size_bytes
        : 0;
    const unsigned payload_index = padding > 0 ? 2 : 1;
    llvm::Value* payload_slot = builder.CreateInBoundsGEP(
        abi_type(binding.source.type), address,
        {builder.getInt32(0), builder.getInt32(payload_index)},
        temp_name("choice.payload.slot"));
    auto* payload_array = llvm::ArrayType::get(
        llvm::Type::getInt8Ty(module_builder.context), choice.payload_size_bytes);
    llvm::Value* payload_base = builder.CreateInBoundsGEP(
        payload_array, payload_slot, {builder.getInt32(0), builder.getInt64(0)},
        temp_name("choice.payload.base"));
    for (std::size_t i = 0; i < binding.binding_names.size(); ++i) {
        const DirectFieldInfo& field = item.payload_fields[i];
        llvm::Value* field_ptr = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), payload_base,
            {builder.getInt64(field.offset_bytes)}, temp_name("choice.payload.field.ptr"));
        const std::string identity = binding_identity(
            i < binding.binding_keys.size() ? binding.binding_keys[i] : "",
            binding.binding_names[i]);
        if (is_direct_ref_type(field.type)) {
            // Borrow payload (try_get Ok): the binding is the owner
            // address itself, so field access and write-through
            // reach the arena slot.
            llvm::LoadInst* owner = builder.CreateLoad(
                llvm::PointerType::getUnqual(module_builder.context), field_ptr,
                temp_name("choice.payload.borrow"));
            owner->setAlignment(llvm::Align(field.align_bytes));
            addresses_by_identity[identity] = owner;
            values_by_identity.erase(identity);
            object_types_by_identity[identity] = field.type;
            continue;
        }
        if (i < binding.binding_borrowed.size() &&
            binding.binding_borrowed[i]) {
            // `ref payload` binding under a borrowed scrutinee:
            // the binding is the payload slot address inside the
            // owner, never a shallow copy that would share the
            // allocation and drop it twice. Reads load through
            // the address; the type is `ref payload`, so
            // mutation/move through the binding was already
            // rejected in the frontend.
            addresses_by_identity[identity] = field_ptr;
            values_by_identity.erase(identity);
            object_types_by_identity[identity] = "ref " + field.type;
            continue;
        }
        llvm::Value* loaded = load_from_align(
            field_ptr, field.type, field.align_bytes, temp_name("choice.payload.field"));
        if (type_info(field.type).kind == DirectTypeKind::Pool) {
            // Inline storage: the binding is a place, so spill it
            // to a stack slot; Pool methods then reach this slot
            // (alloc/reset write len/generation, get points into
            // its slots) instead of a detached SSA copy.
            llvm::Value* slot = create_entry_alloca(
                abi_type(field.type), field.align_bytes,
                temp_name("choice.payload.pool.addr"));
            store_to_align(slot, field.type, field.align_bytes, loaded);
            addresses_by_identity[identity] = slot;
            values_by_identity.erase(identity);
            continue;
        }
        values_by_identity[identity] = loaded;
        addresses_by_identity.erase(identity);
    }
}

void FunctionBuilder::build_switch(const LirSwitchInst& switch_inst) {
    if (switch_inst.cases.size() == 1 && switch_inst.cases.front().tag == "_" &&
        switch_inst.cases.front().bindings.empty()) {
        builder.CreateBr(blocks_by_label.at(switch_inst.cases.front().targetLabel));
        return;
    }
    const DirectTypeInfo choice =
        type_info(strip_direct_ref(normalize_direct_type(switch_inst.value.type)));
    llvm::Value* tag = nullptr;
    if (is_direct_ref_type(normalize_direct_type(switch_inst.value.type))) {
        // Borrowed scrutinee: read the tag from the owner's
        // storage. The value may be a pointer SSA (a returned
        // `ref Choice`), where extracting from a materialized
        // copy would not even type-check in LLVM.
        llvm::Value* address = materialize_address(
            switch_inst.value,
            strip_direct_ref(normalize_direct_type(switch_inst.value.type)));
        llvm::Value* tag_ptr = builder.CreateInBoundsGEP(
            abi_type(switch_inst.value.type), address,
            {builder.getInt32(0), builder.getInt32(0)},
            temp_name("choice.tag.ptr"));
        llvm::LoadInst* loaded = builder.CreateLoad(
            llvm::Type::getInt32Ty(module_builder.context), tag_ptr,
            temp_name("choice.tag"));
        loaded->setAlignment(llvm::Align(choice.tag_size_bytes));
        tag = loaded;
    } else {
        llvm::Value* value =
            materialize_value(switch_inst.value, switch_inst.value.type);
        tag = builder.CreateExtractValue(value, {0}, temp_name("choice.tag"));
    }
    llvm::SwitchInst* switch_builder = builder.CreateSwitch(
        tag, blocks_by_label.at(switch_inst.defaultLabel),
        static_cast<unsigned>(switch_inst.cases.size()));
    for (const LirSwitchCase& item : switch_inst.cases) {
        if (item.tag == "_") {
            continue;
        }
        const DirectCaseInfo& case_info = find_case(choice, item.tag);
        switch_builder->addCase(
            builder.getInt32(static_cast<unsigned>(case_index(choice, case_info))),
            blocks_by_label.at(item.targetLabel));
    }
}

bool FunctionBuilder::build_try(const LirTryInst& try_inst) {
    const DirectTypeInfo choice =
        type_info(strip_direct_ref(normalize_direct_type(try_inst.value.type)));
    const DirectCaseInfo& ok = find_case(choice, "Ok");
    llvm::Value* tag = nullptr;
    if (is_direct_ref_type(normalize_direct_type(try_inst.value.type))) {
        llvm::Value* address = materialize_address(
            try_inst.value,
            strip_direct_ref(normalize_direct_type(try_inst.value.type)));
        llvm::Value* tag_ptr = builder.CreateInBoundsGEP(
            abi_type(try_inst.value.type), address,
            {builder.getInt32(0), builder.getInt32(0)},
            temp_name("try.tag.ptr"));
        llvm::LoadInst* loaded = builder.CreateLoad(
            llvm::Type::getInt32Ty(module_builder.context), tag_ptr,
            temp_name("try.tag"));
        loaded->setAlignment(llvm::Align(choice.tag_size_bytes));
        tag = loaded;
    } else {
        llvm::Value* value =
            materialize_value(try_inst.value, try_inst.value.type);
        tag = builder.CreateExtractValue(value, {0}, temp_name("try.tag"));
    }
    llvm::Value* is_ok = builder.CreateICmpEQ(
        tag, builder.getInt32(static_cast<unsigned>(case_index(choice, ok))),
        temp_name("try.is_ok"));
    llvm::BasicBlock* fail_block = blocks_by_label.at(try_inst.failLabel);
    if (!try_inst.successLabel.empty()) {
        builder.CreateCondBr(is_ok, blocks_by_label.at(try_inst.successLabel), fail_block);
        return true;
    }
    llvm::BasicBlock* success_block = inline_block("try.ok");
    builder.CreateCondBr(is_ok, success_block, fail_block);
    builder.SetInsertPoint(success_block);
    materialize_binding(PendingBinding{
        try_inst.value, ok.name, {try_inst.okName}, {try_inst.okBindingKey}});
    return false;
}

void FunctionBuilder::emit_owned_drop(std::string_view type_text, llvm::Value* address) {
    const std::string normalized = normalize_direct_type(type_text);
    if (is_direct_ref_type(normalized)) {
        return;
    }
    const DirectTypeInfo info = type_info(normalized);
    if (!info.owned_drop) {
        return;
    }
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    if (info.kind == DirectTypeKind::Fn) {
        emit_closure_drop(normalized, address);
        return;
    }
    if (info.kind == DirectTypeKind::String) {
        llvm::Value* value = load_from(address, normalized, temp_name("load"));
        llvm::Value* data = builder.CreateExtractValue(
            value, {0}, temp_name("string.drop.data"));
        builder.CreateCall(
            module_builder.runtime_function("claw.runtime.string.free", void_type, {pointer_type}),
            {data});
        return;
    }
    if (info.kind == DirectTypeKind::Vec ||
        info.kind == DirectTypeKind::Set ||
        info.kind == DirectTypeKind::Map ||
        info.kind == DirectTypeKind::Queue) {
        if (type_info(info.element_type).owned_drop) {
            // Outlined glue: an element containing its own
            // container (Node { kids: Vec[Node] }, a Map value
            // holding its own Map) recurses through the call,
            // dropping remaining elements/pairs exactly once in
            // reverse order, innermost buffer last at every
            // level. A Map pair is Tuple[K, V], so its drop is
            // the tuple drop: key, then value, per pair.
            const bool hashed = info.kind == DirectTypeKind::Set ||
                info.kind == DirectTypeKind::Map;
            builder.CreateCall(
                hashed
                    ? module_builder.hashed_drop_function(info.element_type)
                    : info.kind == DirectTypeKind::Queue
                        ? module_builder.queue_drop_function(
                              info.element_type)
                        : module_builder.vec_drop_function(
                              info.element_type),
                {address});
            return;
        }
        // Plain scalar and Id[T] elements carry no drop glue, so
        // freeing the buffer is the complete drop.
        llvm::Value* value = load_from(address, normalized, temp_name("load"));
        llvm::Value* data = builder.CreateExtractValue(
            value, {0}, temp_name("vec.drop.data"));
        builder.CreateCall(
            module_builder.runtime_function("claw.runtime.string.free", void_type, {pointer_type}),
            {data});
        return;
    }
    if (info.kind == DirectTypeKind::Arena) {
        // Outlined glue: a payload containing its own Arena[T]
        // (Node { children: Arena[Node] }) recurses through the
        // call, dropping nested payloads exactly once, innermost
        // arena last-allocated first at every level.
        llvm::Value* handle = load_from(address, normalized, temp_name("load"));
        emit_arena_drop_payloads(handle, info.element_type);
        builder.CreateCall(
            module_builder.runtime_function("claw.runtime.arena.free", void_type, {pointer_type}),
            {handle});
        return;
    }
    if (info.kind == DirectTypeKind::Pool) {
        // Inline storage: drop the live payloads in reverse
        // allocation order; there is no heap storage to free.
        emit_pool_drop_payloads(address, normalized);
        return;
    }
    if (info.kind == DirectTypeKind::Anchor) {
        llvm::Value* cell = load_from(address, normalized, temp_name("load"));
        if (type_info(info.element_type).owned_drop) {
            // Same recursion boundary as Arena: Anchor[Node] inside
            // Node drops through the outlined glue, not inline.
            builder.CreateCall(
                module_builder.anchor_drop_function(info.element_type), {cell});
        } else {
            builder.CreateCall(
                module_builder.runtime_function("claw.runtime.anchor.free", void_type, {pointer_type}),
                {cell});
        }
        return;
    }
    if (info.kind == DirectTypeKind::Array) {
        // Owned elements drop exactly once in reverse index order
        // (PRD section 22 point 5), recursing into nested Arrays,
        // shapes, choices, Anchor/Arena and Vecs.
        for (std::size_t i = info.array_length; i-- > 0;) {
            llvm::Value* element_address = builder.CreateInBoundsGEP(
                abi_type(normalized), address,
                {builder.getInt64(0), builder.getInt64(i)},
                temp_name("array.drop.element.addr"));
            emit_owned_drop(info.element_type, element_address);
        }
        return;
    }
    if (info.kind == DirectTypeKind::Tuple || info.kind == DirectTypeKind::Shape) {
        if (info.kind == DirectTypeKind::Shape) {
            // The user `Drop` runs first, exactly once, with
            // `ref mut self` over the still-live fields; the
            // fields then drop in declaration order. A defect
            // inside the user drop aborts by name and nothing
            // after it drops (no unwinding).
            if (const LirFunction* drop = direct_drop_method(
                    module_builder.program, normalized)) {
                llvm::Function* callee = module_builder.functions_by_symbol.at(
                    drop->linkage.symbol);
                const LirParam& receiver = drop->params.front();
                llvm::Value* argument =
                    param_is_address(module_builder.program, receiver)
                        ? address
                        : load_from(address, receiver.type,
                                    temp_name("drop.self"));
                builder.CreateCall(callee, {argument});
            }
        }
        for (std::size_t i = 0; i < info.fields.size(); ++i) {
            if (!type_info(info.fields[i].type).owned_drop) {
                continue;
            }
            llvm::Value* field_address = builder.CreateInBoundsGEP(
                abi_type(normalized), address,
                {builder.getInt32(0), builder.getInt32(static_cast<unsigned>(i))},
                temp_name(info.kind == DirectTypeKind::Tuple ? "tuple.drop.field.addr"
                                                             : "shape.drop.field.addr"));
            emit_owned_drop(info.fields[i].type, field_address);
        }
        return;
    }
    if (info.kind == DirectTypeKind::Choice) {
        std::vector<std::size_t> dropping_cases;
        for (std::size_t i = 0; i < info.cases.size(); ++i) {
            const bool drops = std::any_of(
                info.cases[i].payload_types.begin(), info.cases[i].payload_types.end(),
                [&](const std::string& payload) { return type_info(payload).owned_drop; });
            if (drops) {
                dropping_cases.push_back(i);
            }
        }
        if (dropping_cases.empty()) {
            return;
        }
        llvm::Value* tag_address = builder.CreateInBoundsGEP(
            abi_type(normalized), address, {builder.getInt32(0), builder.getInt32(0)},
            temp_name("choice.drop.tag.addr"));
        llvm::LoadInst* tag = builder.CreateLoad(
            llvm::Type::getInt32Ty(module_builder.context), tag_address,
            temp_name("choice.drop.tag"));
        tag->setAlignment(llvm::Align(info.tag_size_bytes));
        llvm::BasicBlock* done_block = inline_block("drop.choice.done");
        llvm::SwitchInst* switch_builder = builder.CreateSwitch(
            tag, done_block, static_cast<unsigned>(dropping_cases.size()));
        std::vector<std::pair<std::size_t, llvm::BasicBlock*>> case_blocks;
        for (const std::size_t case_idx : dropping_cases) {
            llvm::BasicBlock* case_block = inline_block("drop.choice.case");
            case_blocks.emplace_back(case_idx, case_block);
            switch_builder->addCase(
                builder.getInt32(static_cast<unsigned>(case_idx)), case_block);
        }
        for (const auto& [case_idx, case_block] : case_blocks) {
            builder.SetInsertPoint(case_block);
            const DirectCaseInfo& item = info.cases[case_idx];
            for (std::size_t i = 0; i < item.payload_types.size(); ++i) {
                if (!type_info(item.payload_types[i]).owned_drop) {
                    continue;
                }
                const std::size_t offset =
                    info.payload_offset_bytes + item.payload_fields[i].offset_bytes;
                llvm::Value* payload_address = builder.CreateInBoundsGEP(
                    llvm::Type::getInt8Ty(module_builder.context), address,
                    {builder.getInt64(offset)}, temp_name("choice.drop.payload.addr"));
                emit_owned_drop(item.payload_types[i], payload_address);
            }
            builder.CreateBr(done_block);
        }
        builder.SetInsertPoint(done_block);
    }
}

void FunctionBuilder::emit_arena_drop_payloads(
    llvm::Value* handle, std::string_view payload_type) {
    if (!type_info(payload_type).owned_drop) {
        return;
    }
    builder.CreateCall(module_builder.arena_drop_function(payload_type), {handle});
}

void FunctionBuilder::emit_pool_drop_payloads(
    llvm::Value* address, std::string_view pool_type) {
    const DirectTypeInfo pool = type_info(pool_type);
    if (!type_info(pool.element_type).owned_drop) {
        return;
    }
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    llvm::Value* len_ptr = builder.CreateInBoundsGEP(
        abi_type(pool_type), address, {builder.getInt32(0), builder.getInt32(2)},
        temp_name("pool.drop.len.ptr"));
    llvm::LoadInst* count = builder.CreateLoad(
        i64_type, len_ptr, temp_name("pool.drop.len"));
    count->setAlignment(llvm::Align(8));
    llvm::Value* index_slot = create_entry_alloca(
        i64_type, 8, temp_name("pool.drop.index.addr"));
    builder.CreateStore(count, index_slot);
    llvm::BasicBlock* cond_block = inline_block("pool.drop.cond");
    llvm::BasicBlock* body_block = inline_block("pool.drop.body");
    llvm::BasicBlock* done_block = inline_block("pool.drop.done");
    builder.CreateBr(cond_block);
    builder.SetInsertPoint(cond_block);
    llvm::Value* index = builder.CreateLoad(i64_type, index_slot, temp_name("pool.drop.index"));
    builder.CreateCondBr(
        builder.CreateICmpSGT(index, builder.getInt64(0), temp_name("pool.drop.more")),
        body_block, done_block);
    builder.SetInsertPoint(body_block);
    llvm::Value* slot_index =
        builder.CreateSub(index, builder.getInt64(1), temp_name("pool.drop.slot.index"));
    builder.CreateStore(slot_index, index_slot);
    llvm::Value* slot = builder.CreateInBoundsGEP(
        abi_type(pool_type), address,
        {builder.getInt32(0), builder.getInt32(3), slot_index},
        temp_name("pool.drop.slot"));
    emit_owned_drop(pool.element_type, slot);
    builder.CreateBr(cond_block);
    builder.SetInsertPoint(done_block);
}

void FunctionBuilder::emit_arena_drop_payloads_loop(
    llvm::Value* handle, std::string_view payload_type) {
    if (!type_info(payload_type).owned_drop) {
        return;
    }
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    llvm::Value* count = builder.CreateCall(
        module_builder.runtime_function("claw.runtime.arena.len", i64_type, {pointer_type}),
        {handle}, temp_name("arena.drop.len"));
    llvm::Value* index_slot = create_entry_alloca(
        i64_type, 8, temp_name("arena.drop.index.addr"));
    builder.CreateStore(count, index_slot);
    llvm::BasicBlock* cond_block = inline_block("arena.drop.cond");
    llvm::BasicBlock* body_block = inline_block("arena.drop.body");
    llvm::BasicBlock* done_block = inline_block("arena.drop.done");
    builder.CreateBr(cond_block);
    builder.SetInsertPoint(cond_block);
    llvm::Value* index = builder.CreateLoad(i64_type, index_slot, temp_name("arena.drop.index"));
    builder.CreateCondBr(
        builder.CreateICmpSGT(index, builder.getInt64(0), temp_name("arena.drop.more")),
        body_block, done_block);
    builder.SetInsertPoint(body_block);
    llvm::Value* slot_index =
        builder.CreateSub(index, builder.getInt64(1), temp_name("arena.drop.slot.index"));
    builder.CreateStore(slot_index, index_slot);
    llvm::Value* slot = builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.arena.slot", pointer_type, {pointer_type, i64_type}),
        {handle, slot_index}, temp_name("arena.drop.slot"));
    emit_owned_drop(payload_type, slot);
    builder.CreateBr(cond_block);
    builder.SetInsertPoint(done_block);
}

void FunctionBuilder::emit_vec_drop_loop(
    llvm::Value* address, std::string_view element_type, bool hashed_slots,
    bool queue_slots) {
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    llvm::Value* data = nullptr;
    llvm::Value* count = nullptr;
    llvm::Value* floor = builder.getInt64(0);
    if (hashed_slots) {
        // Hashed header {ptr, live, cap, used, first_live}:
        // walk [first_live, used) backwards, skipping holes.
        llvm::LoadInst* header = builder.CreateLoad(
            module_builder.hashed_buffer_type, address,
            temp_name("hashed.drop.load"));
        header->setAlignment(llvm::Align(8));
        data = builder.CreateExtractValue(
            header, {0}, temp_name("vec.drop.data"));
        count = builder.CreateExtractValue(
            header, {3}, temp_name("hashed.drop.used"));
        floor = builder.CreateExtractValue(
            header, {4}, temp_name("hashed.drop.first_live"));
    } else if (queue_slots) {
        // Queue header {ptr, len, cap, head} (i50): walk
        // [head, head + len) backwards at the plain stride;
        // slots before head were moved out by pop and drop
        // nothing here.
        llvm::LoadInst* header = builder.CreateLoad(
            module_builder.queue_buffer_type, address,
            temp_name("queue.drop.load"));
        header->setAlignment(llvm::Align(8));
        data = builder.CreateExtractValue(
            header, {0}, temp_name("vec.drop.data"));
        floor = builder.CreateExtractValue(
            header, {3}, temp_name("queue.drop.head"));
        count = builder.CreateAdd(
            floor,
            builder.CreateExtractValue(
                header, {1}, temp_name("queue.drop.len")),
            temp_name("queue.drop.end"));
    } else {
        const std::string vec_type = "Vec[" + std::string(element_type) + "]";
        llvm::Value* value =
            load_from(address, vec_type, temp_name("vec.drop.load"));
        data = builder.CreateExtractValue(
            value, {0}, temp_name("vec.drop.data"));
        count = builder.CreateExtractValue(
            value, {1}, temp_name("vec.drop.len"));
    }
    emit_collection_drop_range(data, floor, count, element_type,
                               hashed_slots);
    builder.CreateCall(
        module_builder.runtime_function("claw.runtime.string.free", void_type, {pointer_type}),
        {data});
}

void FunctionBuilder::emit_collection_drop_range(
    llvm::Value* data, llvm::Value* floor, llvm::Value* count,
    std::string_view element_type, bool hashed_slots) {
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    // Live elements in [floor, count) drop exactly once in
    // reverse order (PRD section 22 point 5); an element moved
    // out by pop/remove/replace is no longer live (Vec len, or
    // a Set/Map hole), so it is never dropped here. The caller
    // has already published the container's new length, so
    // element Drop code observes the post-operation container
    // and no element can drop twice.
    llvm::Value* index_slot = create_entry_alloca(
        i64_type, 8, temp_name("vec.drop.index.addr"));
    builder.CreateStore(count, index_slot);
    llvm::BasicBlock* cond_block = inline_block("vec.drop.cond");
    llvm::BasicBlock* body_block = inline_block("vec.drop.body");
    llvm::BasicBlock* done_block = inline_block("vec.drop.done");
    builder.CreateBr(cond_block);
    builder.SetInsertPoint(cond_block);
    llvm::Value* index = builder.CreateLoad(i64_type, index_slot, temp_name("vec.drop.index"));
    builder.CreateCondBr(
        builder.CreateICmpSGT(index, floor, temp_name("vec.drop.more")),
        body_block, done_block);
    builder.SetInsertPoint(body_block);
    llvm::Value* slot_index =
        builder.CreateSub(index, builder.getInt64(1), temp_name("vec.drop.slot.index"));
    builder.CreateStore(slot_index, index_slot);
    // Set/Map slots are wider than the element (trailing stored
    // hash / hole marker); the element itself still sits at
    // the slot base, and a hole (marker 0) drops nothing: its
    // owned parts were dropped or moved out at remove time.
    llvm::Value* slot = hashed_slots
        ? builder.CreateInBoundsGEP(
              llvm::Type::getInt8Ty(module_builder.context), data,
              {builder.CreateMul(
                  slot_index,
                  builder.getInt64(static_cast<std::int64_t>(
                      direct_hash_slot_stride(type_info(element_type)))),
                  temp_name("vec.drop.slot.offset"))},
              temp_name("vec.drop.element.addr"))
        : builder.CreateInBoundsGEP(
              slot_abi_type(element_type), data, {slot_index},
              temp_name("vec.drop.element.addr"));
    if (hashed_slots) {
        const DirectTypeInfo slot_info = type_info(element_type);
        llvm::Value* hash_ptr = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), slot,
            {builder.getInt64(static_cast<std::int64_t>(
                direct_hash_slot_offset(slot_info)))},
            temp_name("hashed.drop.hash.ptr"));
        llvm::LoadInst* stored_hash = builder.CreateLoad(
            i64_type, hash_ptr, temp_name("hashed.drop.stored.hash"));
        stored_hash->setAlignment(llvm::Align(8));
        llvm::BasicBlock* drop_block = inline_block("hashed.drop.live");
        builder.CreateCondBr(
            builder.CreateICmpSLT(
                stored_hash, builder.getInt64(0),
                temp_name("hashed.drop.is_live")),
            drop_block, cond_block);
        builder.SetInsertPoint(drop_block);
    }
    emit_owned_drop(element_type, slot);
    builder.CreateBr(cond_block);
    builder.SetInsertPoint(done_block);
}

void FunctionBuilder::set_drop_flag(const std::string& identity, bool value) {
    const auto found = drop_flags_by_identity.find(identity);
    if (found == drop_flags_by_identity.end()) {
        return;
    }
    llvm::StoreInst* store = builder.CreateStore(
        value ? builder.getTrue() : builder.getFalse(), found->second);
    store->setAlignment(llvm::Align(1));
}

void FunctionBuilder::build_drop(const LirDropInst& drop) {
    const std::string normalized = normalize_direct_type(drop.type);
    if (is_direct_ref_type(normalized) || !type_info(normalized).owned_drop) {
        return;
    }
    const std::string identity = binding_identity(drop.bindingKey, drop.name);
    if (drop.conditional) {
        const auto flag = drop_flags_by_identity.find(identity);
        if (flag != drop_flags_by_identity.end()) {
            llvm::LoadInst* present = builder.CreateLoad(
                llvm::Type::getInt1Ty(module_builder.context), flag->second,
                temp_name("drop.flag"));
            present->setAlignment(llvm::Align(1));
            llvm::BasicBlock* drop_block = inline_block("drop.conditional");
            llvm::BasicBlock* join_block = inline_block("drop.join");
            builder.CreateCondBr(present, drop_block, join_block);
            builder.SetInsertPoint(drop_block);
            const LirValue value{drop.name, drop.type, false, drop.bindingKey};
            llvm::Value* address = materialize_address(value, drop.type);
            emit_owned_drop(normalized, address);
            set_drop_flag(identity, false);
            builder.CreateBr(join_block);
            builder.SetInsertPoint(join_block);
            return;
        }
    }
    const LirValue value{drop.name, drop.type, false, drop.bindingKey};
    llvm::Value* address = materialize_address(value, drop.type);
    emit_owned_drop(normalized, address);
    set_drop_flag(identity, false);
}

void FunctionBuilder::build_str_range_view(const LirStrRangeViewInst& view) {
    llvm::Value* receiver = materialize_value(view.receiver, "Str");
    llvm::Value* base_pointer =
        builder.CreateExtractValue(receiver, {0}, temp_name("str.ptr"));
    llvm::Value* length = builder.CreateExtractValue(receiver, {1}, temp_name("str.len"));
    // Endpoints are USize (0.4 ratification): already i64, and
    // negative endpoints are unrepresentable, so no sign check
    // remains. The one new hazard is inclusive end == USize
    // maximum, where end + 1 would wrap to 0; that range is
    // invalid, and the defect reports the saturated end.
    llvm::Value* range = materialize_value(view.range, "Range[USize]");
    llvm::Value* start_i64 = builder.CreateExtractValue(range, {0}, temp_name("str.range.start"));
    llvm::Value* end_i64 = builder.CreateExtractValue(range, {1}, temp_name("str.range.end"));
    llvm::Value* inclusive =
        builder.CreateExtractValue(range, {2}, temp_name("str.range.inclusive"));

    llvm::Value* ordered =
        builder.CreateICmpULE(start_i64, end_i64, temp_name("str.range.ordered"));
    llvm::Value* end_is_max = builder.CreateICmpEQ(
        end_i64, builder.getInt64(-1), temp_name("str.range.end.is_max"));
    llvm::Value* inclusive_overflow = builder.CreateAnd(
        inclusive, end_is_max, temp_name("str.range.inclusive.overflow"));
    llvm::Value* end_plus_one =
        builder.CreateAdd(end_i64, builder.getInt64(1), temp_name("str.range.end.plus_one"));
    llvm::Value* effective_end = builder.CreateSelect(
        inclusive,
        builder.CreateSelect(inclusive_overflow, end_i64, end_plus_one,
                             temp_name("str.range.end.saturated")),
        end_i64, temp_name("str.range.end.exclusive"));
    llvm::Value* start_within =
        builder.CreateICmpULE(start_i64, length, temp_name("str.range.start.within"));
    llvm::Value* end_within =
        builder.CreateICmpULE(effective_end, length, temp_name("str.range.end.within"));
    llvm::Value* endpoints_safe = builder.CreateAnd(
        start_within, end_within, temp_name("str.range.endpoints.safe"));
    llvm::Value* not_overflow = builder.CreateNot(
        inclusive_overflow, temp_name("str.range.not_overflow"));
    llvm::Value* range_checks =
        builder.CreateAnd(not_overflow, ordered, temp_name("str.range.checks"));
    llvm::Value* valid =
        builder.CreateAnd(range_checks, endpoints_safe, temp_name("str.range.valid"));

    llvm::BasicBlock* valid_block = inline_block("str.range.bounds_ok");
    llvm::BasicBlock* invalid_block = inline_block("str.range.invalid");
    llvm::BasicBlock* end_check_block = inline_block("str.range.check_end_utf8");
    llvm::BasicBlock* success_block = inline_block("str.range.success");
    llvm::BasicBlock* join_block = inline_block("str.range.join");
    builder.CreateCondBr(valid, valid_block, invalid_block);
    builder.SetInsertPoint(valid_block);

    const auto boundary_check = [&](llvm::Value* offset, llvm::BasicBlock* next_block,
                                    const char* suffix) {
        const std::string prefix = std::string("str.range.") + suffix;
        llvm::Value* at_zero =
            builder.CreateICmpEQ(offset, builder.getInt64(0), temp_name(prefix + ".at_zero"));
        llvm::Value* at_end =
            builder.CreateICmpEQ(offset, length, temp_name(prefix + ".at_end"));
        llvm::Value* natural =
            builder.CreateOr(at_zero, at_end, temp_name(prefix + ".natural_boundary"));
        llvm::BasicBlock* inspect_block = inline_block(prefix + ".inspect");
        llvm::BasicBlock* byte_block = inline_block(prefix + ".byte");
        builder.CreateCondBr(natural, next_block, inspect_block);
        builder.SetInsertPoint(inspect_block);
        llvm::Value* in_string =
            builder.CreateICmpULT(offset, length, temp_name(prefix + ".in_string"));
        builder.CreateCondBr(in_string, byte_block, invalid_block);
        builder.SetInsertPoint(byte_block);
        llvm::Value* byte_pointer = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), base_pointer, {offset},
            temp_name(prefix + ".byte_ptr"));
        llvm::LoadInst* byte_value = builder.CreateLoad(
            llvm::Type::getInt8Ty(module_builder.context), byte_pointer,
            temp_name(prefix + ".byte"));
        byte_value->setAlignment(llvm::Align(1));
        llvm::Value* byte_class =
            builder.CreateAnd(byte_value, builder.getInt8(192), temp_name(prefix + ".byte_class"));
        llvm::Value* is_boundary = builder.CreateICmpNE(
            byte_class, builder.getInt8(128), temp_name(prefix + ".is_boundary"));
        builder.CreateCondBr(is_boundary, next_block, invalid_block);
    };

    boundary_check(start_i64, end_check_block, "start");
    builder.SetInsertPoint(end_check_block);
    boundary_check(effective_end, success_block, "end");
    builder.SetInsertPoint(success_block);
    llvm::Value* result_pointer = builder.CreateInBoundsGEP(
        llvm::Type::getInt8Ty(module_builder.context), base_pointer, {start_i64},
        temp_name("str.range.result_ptr"));
    llvm::Value* result_length =
        builder.CreateSub(effective_end, start_i64, temp_name("str.range.result_len"));
    llvm::Value* slice_base = builder.CreateInsertValue(
        llvm::PoisonValue::get(module_builder.slice_type), result_pointer, {0},
        temp_name("str.range.slice_ptr"));
    const std::string slice_name = temp_name("str.range.slice");
    llvm::Value* slice = builder.CreateInsertValue(
        slice_base, result_length, {1}, slice_name);
    values_by_identity[slice_name] = slice;
    if (view.safeResult) {
        llvm::Value* slot = create_entry_alloca(
            abi_type(view.type), type_info(view.type).align_bytes,
            temp_name(sanitize_local_name(view.result) + ".str.range.maybe.addr"));
        const LirValue borrowed{slice_name, "ref Str", false};
        construct_choice(slot, view.type, "Some", {borrowed});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(invalid_block);
        construct_choice(slot, view.type, "None", {});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        addresses_by_identity[view.result] = slot;
        values_by_identity.erase(view.result);
        return;
    }
    builder.CreateBr(join_block);
    builder.SetInsertPoint(invalid_block);
    // Named defect with the range and length already materialized
    // for the checks above (end is the exclusive end).
    emit_defect_call(
        module_builder.str_range_out_of_bounds_function(),
        {start_i64, effective_end, length});

    builder.SetInsertPoint(join_block);
    values_by_identity[view.result] = slice;
    addresses_by_identity.erase(view.result);
}

namespace {

llvm::Function* declare_drop_function(
    ModuleBuilder& owner,
    std::unordered_map<std::string, llvm::Function*>& cache,
    std::vector<std::pair<ModuleBuilder::DropGlueKind, std::string>>& queue,
    ModuleBuilder::DropGlueKind kind,
    std::string_view payload_type) {
    const std::string key(payload_type);
    if (const auto found = cache.find(key); found != cache.end()) {
        return found->second;
    }
    auto* pointer_type = llvm::PointerType::getUnqual(owner.context);
    auto* function_type = llvm::FunctionType::get(
        llvm::Type::getVoidTy(owner.context), {pointer_type}, false);
    const char* prefix = kind == ModuleBuilder::DropGlueKind::Arena
        ? "claw.drop.arena."
        : kind == ModuleBuilder::DropGlueKind::Anchor
            ? "claw.drop.anchor."
            : kind == ModuleBuilder::DropGlueKind::HashedBuffer
                ? "claw.drop.hashed."
                : kind == ModuleBuilder::DropGlueKind::Queue
                    ? "claw.drop.queue."
                    : "claw.drop.vec.";
    const std::string symbol = std::string(prefix) +
        std::to_string(cache.size());
    auto* function = llvm::Function::Create(
        function_type, llvm::GlobalValue::InternalLinkage, symbol, owner.module.get());
    cache.emplace(key, function);
    queue.emplace_back(kind, key);
    return function;
}

} // namespace

llvm::Function* ModuleBuilder::arena_drop_function(std::string_view payload_type) {
    return declare_drop_function(
        *this, arena_drop_functions, drop_function_queue, DropGlueKind::Arena,
        payload_type);
}

llvm::Function* ModuleBuilder::anchor_drop_function(std::string_view payload_type) {
    return declare_drop_function(
        *this, anchor_drop_functions, drop_function_queue, DropGlueKind::Anchor,
        payload_type);
}

llvm::Function* ModuleBuilder::vec_drop_function(std::string_view element_type) {
    return declare_drop_function(
        *this, vec_drop_functions, drop_function_queue, DropGlueKind::Vec,
        element_type);
}

llvm::Function* ModuleBuilder::hashed_drop_function(
    std::string_view element_type) {
    return declare_drop_function(
        *this, hashed_drop_functions, drop_function_queue,
        DropGlueKind::HashedBuffer, element_type);
}

llvm::Function* ModuleBuilder::queue_drop_function(
    std::string_view element_type) {
    return declare_drop_function(
        *this, queue_drop_functions, drop_function_queue,
        DropGlueKind::Queue, element_type);
}

void ModuleBuilder::build_drop_functions() {
    // Drain until empty: a glue body can queue the glue for a
    // nested Arena/Anchor/Vec payload or element type it drops.
    for (std::size_t i = 0; i < drop_function_queue.size(); ++i) {
        const auto [kind, payload_type] = drop_function_queue[i];
        llvm::Function* function = kind == DropGlueKind::Arena
            ? arena_drop_functions.at(payload_type)
            : kind == DropGlueKind::Anchor
                ? anchor_drop_functions.at(payload_type)
                : kind == DropGlueKind::HashedBuffer
                    ? hashed_drop_functions.at(payload_type)
                    : kind == DropGlueKind::Queue
                        ? queue_drop_functions.at(payload_type)
                        : vec_drop_functions.at(payload_type);
        LirFunction synthetic;
        synthetic.name = function->getName().str();
        FunctionBuilder builder(*this, synthetic);
        builder.llvm_function = function;
        auto* entry = llvm::BasicBlock::Create(context, "entry", function);
        builder.builder.SetInsertPoint(entry);
        llvm::Value* handle = function->getArg(0);
        if (kind == DropGlueKind::Arena) {
            builder.emit_arena_drop_payloads_loop(handle, payload_type);
        } else if (kind == DropGlueKind::Vec ||
                   kind == DropGlueKind::HashedBuffer ||
                   kind == DropGlueKind::Queue) {
            builder.emit_vec_drop_loop(
                handle, payload_type, kind == DropGlueKind::HashedBuffer,
                kind == DropGlueKind::Queue);
        } else {
            builder.emit_owned_drop(payload_type, handle);
            auto* pointer_type = llvm::PointerType::getUnqual(context);
            builder.builder.CreateCall(
                runtime_function(
                    "claw.runtime.anchor.free", llvm::Type::getVoidTy(context),
                    {pointer_type}),
                {handle});
        }
        builder.builder.CreateRetVoid();
    }
    drop_function_queue.clear();
}

} // namespace claw::codegen::direct
