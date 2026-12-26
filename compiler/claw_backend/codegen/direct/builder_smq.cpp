#include "claw_backend/codegen/direct/builder_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace claw::codegen::direct {
namespace {

// splitmix64 finalizer: a fixed, deterministic mix so equal
// values hash equal in every run and small integers spread
// across the search filter instead of clustering.
llvm::Value* mix64(FunctionBuilder& fb, llvm::Value* value) {
    llvm::Value* z = fb.builder.CreateXor(
        value,
        fb.builder.CreateLShr(value, fb.builder.getInt64(30),
                              fb.temp_name("hash.mix.shift")),
        fb.temp_name("hash.mix"));
    z = fb.builder.CreateMul(
        z, fb.builder.getInt64(static_cast<std::int64_t>(
               0xbf58476d1ce4e5b9ULL)),
        fb.temp_name("hash.mix.mul"));
    z = fb.builder.CreateXor(
        z,
        fb.builder.CreateLShr(z, fb.builder.getInt64(27),
                              fb.temp_name("hash.mix.shift")),
        fb.temp_name("hash.mix"));
    z = fb.builder.CreateMul(
        z, fb.builder.getInt64(static_cast<std::int64_t>(
               0x94d049bb133111ebULL)),
        fb.temp_name("hash.mix.mul"));
    return fb.builder.CreateXor(
        z,
        fb.builder.CreateLShr(z, fb.builder.getInt64(31),
                              fb.temp_name("hash.mix.shift")),
        fb.temp_name("hash.mix.done"));
}

// Call a hand-written Hash/Equal method on borrowed addresses,
// exactly as a direct method call passes its receiver/argument:
// address parameters receive the address, by-value parameters a
// load. Admission proved the method exists; UInt64/Bool
// returns are always direct, never sret.
llvm::Value* call_manual_contract(
    FunctionBuilder& fb, const LirFunction* decl,
    const std::vector<llvm::Value*>& addresses, const char* prefix) {
    llvm::Function* callee =
        fb.module_builder.functions_by_symbol.at(decl->linkage.symbol);
    std::vector<llvm::Value*> arguments;
    for (std::size_t i = 0; i < decl->params.size(); ++i) {
        const LirParam& param = decl->params[i];
        arguments.push_back(
            param_is_address(fb.module_builder.program, param)
                ? addresses[i]
                : fb.load_from(
                      addresses[i], param.type,
                      fb.temp_name(std::string(prefix) + ".arg")));
    }
    return fb.builder.CreateCall(
        callee, arguments, fb.temp_name(prefix));
}

llvm::Value* load_header_field(
    FunctionBuilder& fb, llvm::Value* header, unsigned index,
    llvm::Type* type, const char* name) {
    llvm::Value* field = fb.builder.CreateInBoundsGEP(
        fb.module_builder.buffer_type, header,
        {fb.builder.getInt32(0), fb.builder.getInt32(index)},
        fb.temp_name(std::string(name) + ".ptr"));
    llvm::LoadInst* load = fb.builder.CreateLoad(type, field, fb.temp_name(name));
    load->setAlignment(llvm::Align(8));
    return load;
}

llvm::Value* buffer_data(FunctionBuilder& fb, llvm::Value* header) {
    return load_header_field(
        fb, header, 0,
        llvm::PointerType::getUnqual(fb.module_builder.context),
        "smq.data");
}

llvm::Value* buffer_len(FunctionBuilder& fb, llvm::Value* header) {
    return load_header_field(
        fb, header, 1, llvm::Type::getInt64Ty(fb.module_builder.context),
        "smq.len");
}

void store_buffer_len(
    FunctionBuilder& fb, llvm::Value* header, llvm::Value* length) {
    llvm::Value* field = fb.builder.CreateInBoundsGEP(
        fb.module_builder.buffer_type, header,
        {fb.builder.getInt32(0), fb.builder.getInt32(1)},
        fb.temp_name("smq.len.ptr"));
    llvm::StoreInst* store = fb.builder.CreateStore(length, field);
    store->setAlignment(llvm::Align(8));
}

// Slot address for element/pair `index` in a buffer whose data
// pointer is `data`; stride is the slot stride of the stored
// type (a zero-size element's one-byte dummy included).
llvm::Value* slot_at(
    FunctionBuilder& fb, llvm::Value* data, llvm::Value* index,
    std::size_t stride, const char* name) {
    llvm::Value* offset = fb.builder.CreateMul(
        index, fb.builder.getInt64(static_cast<std::int64_t>(stride)),
        fb.temp_name(std::string(name) + ".offset"));
    return fb.builder.CreateInBoundsGEP(
        llvm::Type::getInt8Ty(fb.module_builder.context), data, {offset},
        fb.temp_name(name));
}

// Reserve the append slot through the Vec growth runtime:
// geometric growth, OOM aborts exactly like Vec.push (Set/Map
// insert share that contract; Queue.try_push is the fallible
// form). The caller stores the
// element/pair, then commits.
llvm::Value* reserve_append_slot(
    FunctionBuilder& fb, llvm::Value* header, std::size_t stride,
    std::size_t align_bytes) {
    auto* pointer_type =
        llvm::PointerType::getUnqual(fb.module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(fb.module_builder.context);
    return fb.builder.CreateCall(
        fb.module_builder.runtime_function(
            "claw.runtime.vec.reserve", pointer_type,
            {pointer_type, i64_type, i64_type}),
        {header, fb.builder.getInt64(static_cast<std::int64_t>(stride)),
         fb.builder.getInt64(static_cast<std::int64_t>(align_bytes))},
        fb.temp_name("smq.reserve.slot"));
}

void commit_append(FunctionBuilder& fb, llvm::Value* header) {
    auto* pointer_type =
        llvm::PointerType::getUnqual(fb.module_builder.context);
    fb.builder.CreateCall(
        fb.module_builder.runtime_function(
            "claw.runtime.vec.commit", llvm::Type::getVoidTy(fb.module_builder.context),
            {pointer_type}),
        {header});
}

// The stored key hash trailing a Set/Map slot (layout in
// admission.h): written once at insertion from the incoming
// key's hash, read by every later search, moved with its slot
// by shift-remove, and carried bitwise by buffer growth. It is
// never recomputed from the stored key, so a hand-written Hash
// runs only on the probe/incoming key of each operation. A Map
// value replacement leaves key and hash untouched; a duplicate
// insert stores nothing. The invariant is the Hash contract's
// own: equal keys hash equal, and a stored key's hash/equality
// must not change while it is stored (no ref mut to a stored
// key exists; interior mutation through a field would break
// the same invariant a hash table relies on).
llvm::Value* stored_hash_address(
    FunctionBuilder& fb, llvm::Value* slot_address,
    const DirectTypeInfo& slot) {
    return fb.builder.CreateInBoundsGEP(
        llvm::Type::getInt8Ty(fb.module_builder.context), slot_address,
        {fb.builder.getInt64(
            static_cast<std::int64_t>(direct_hash_slot_offset(slot)))},
        fb.temp_name("smq.stored.hash.ptr"));
}

void store_stored_hash(
    FunctionBuilder& fb, llvm::Value* slot_address,
    const DirectTypeInfo& slot, llvm::Value* hash) {
    llvm::StoreInst* store = fb.builder.CreateStore(
        hash, stored_hash_address(fb, slot_address, slot));
    store->setAlignment(llvm::Align(8));
}

llvm::Value* load_stored_hash(
    FunctionBuilder& fb, llvm::Value* slot_address,
    const DirectTypeInfo& slot) {
    llvm::LoadInst* load = fb.builder.CreateLoad(
        llvm::Type::getInt64Ty(fb.module_builder.context),
        stored_hash_address(fb, slot_address, slot),
        fb.temp_name("smq.stored.hash"));
    load->setAlignment(llvm::Align(8));
    return load;
}

// Append one Set/Map slot: reserve at the hashed stride (OOM
// aborts before anything is stored, exactly like Vec.push),
// store the element/pair at the slot base and its key hash in
// the trailing bytes, then commit publishes both together.
void append_hashed_slot(
    FunctionBuilder& fb, llvm::Value* header,
    const std::string& slot_type, llvm::Value* incoming,
    llvm::Value* key_hash) {
    const DirectTypeInfo slot = fb.type_info(slot_type);
    llvm::Value* destination = reserve_append_slot(
        fb, header, direct_hash_slot_stride(slot),
        direct_hash_slot_align(slot));
    llvm::Value* value = fb.load_from_align(
        incoming, slot_type, slot.align_bytes,
        fb.temp_name("smq.append.value"));
    fb.store_to_align(destination, slot_type, slot.align_bytes, value);
    store_stored_hash(fb, destination, slot, key_hash);
    commit_append(fb, header);
}

// Remove the slot at `index` by shifting every later slot down
// one, preserving insertion order, then len -= 1. The caller
// has already moved out or dropped the removed slot's owned
// parts exactly once; the duplicated bits left beyond the new
// len are never dropped. Caller proves index < len. Set/Map
// slots (`hashed_slots`) shift at the hashed stride and the
// stored hash moves with its element/pair; Queue slots keep
// the plain element stride.
void shift_remove(
    FunctionBuilder& fb, llvm::Value* header,
    const std::string& slot_type, llvm::Value* index, bool hashed_slots) {
    const DirectTypeInfo slot = fb.type_info(slot_type);
    const std::size_t stride = hashed_slots
        ? direct_hash_slot_stride(slot)
        : direct_slot_stride(slot);
    auto* i64_type = llvm::Type::getInt64Ty(fb.module_builder.context);
    llvm::Value* data = buffer_data(fb, header);
    llvm::Value* length = buffer_len(fb, header);
    llvm::Value* cursor_slot =
        fb.create_entry_alloca(i64_type, 8, fb.temp_name("smq.shift.index.addr"));
    fb.builder.CreateStore(index, cursor_slot);
    llvm::BasicBlock* cond_block = fb.inline_block("smq.shift.cond");
    llvm::BasicBlock* body_block = fb.inline_block("smq.shift.body");
    llvm::BasicBlock* done_block = fb.inline_block("smq.shift.done");
    fb.builder.CreateBr(cond_block);
    fb.builder.SetInsertPoint(cond_block);
    llvm::Value* cursor =
        fb.builder.CreateLoad(i64_type, cursor_slot, fb.temp_name("smq.shift.index"));
    llvm::Value* next = fb.builder.CreateAdd(
        cursor, fb.builder.getInt64(1), fb.temp_name("smq.shift.next"));
    fb.builder.CreateCondBr(
        fb.builder.CreateICmpSLT(next, length, fb.temp_name("smq.shift.more")),
        body_block, done_block);
    fb.builder.SetInsertPoint(body_block);
    llvm::Value* source = slot_at(fb, data, next, stride, "smq.shift.source");
    llvm::Value* destination = slot_at(fb, data, cursor, stride, "smq.shift.dest");
    llvm::Value* moved = fb.load_from_align(
        source, slot_type, slot.align_bytes, fb.temp_name("smq.shift.value"));
    fb.store_to_align(destination, slot_type, slot.align_bytes, moved);
    if (hashed_slots) {
        store_stored_hash(
            fb, destination, slot, load_stored_hash(fb, source, slot));
    }
    fb.builder.CreateStore(next, cursor_slot);
    fb.builder.CreateBr(cond_block);
    fb.builder.SetInsertPoint(done_block);
    store_buffer_len(
        fb, header,
        fb.builder.CreateSub(
            length, fb.builder.getInt64(1), fb.temp_name("smq.shift.len")));
}

struct SearchOutcome {
    llvm::Value* found = nullptr; // i1
    llvm::Value* index = nullptr; // i64, valid when found
};

// Linear insertion-order search: each slot's stored hash
// (written at insertion, never recomputed from the stored key)
// filters candidates and equality decides, so a hash collision
// can never produce a false hit and equal keys are found even
// when a hand-written Hash is constant. The key sits at the
// slot base (the element for Set, the pair's first field for
// Map). The loop carries only the index: the first hash match
// that equality confirms exits straight to done, so the
// per-candidate path is one stored-hash load, one compare, and
// one well-predicted branch. Borrows the container and the
// key; drops nothing.
SearchOutcome search_buffer(
    FunctionBuilder& fb, llvm::Value* header,
    const std::string& slot_type, const std::string& key_type,
    llvm::Value* key_address, llvm::Value* key_hash) {
    const DirectTypeInfo slot = fb.type_info(slot_type);
    const std::size_t stride = direct_hash_slot_stride(slot);
    auto* i64_type = llvm::Type::getInt64Ty(fb.module_builder.context);
    auto* i1_type = llvm::Type::getInt1Ty(fb.module_builder.context);
    llvm::Value* data = buffer_data(fb, header);
    llvm::Value* length = buffer_len(fb, header);
    llvm::Value* index_slot =
        fb.create_entry_alloca(i64_type, 8, fb.temp_name("smq.search.index.addr"));
    llvm::Value* found_slot =
        fb.create_entry_alloca(i1_type, 1, fb.temp_name("smq.search.found.addr"));
    llvm::Value* result_slot =
        fb.create_entry_alloca(i64_type, 8, fb.temp_name("smq.search.result.addr"));
    fb.builder.CreateStore(fb.builder.getInt64(0), index_slot);
    fb.builder.CreateStore(fb.builder.getFalse(), found_slot);
    fb.builder.CreateStore(fb.builder.getInt64(0), result_slot);
    llvm::BasicBlock* cond_block = fb.inline_block("smq.search.cond");
    llvm::BasicBlock* body_block = fb.inline_block("smq.search.body");
    llvm::BasicBlock* equal_block = fb.inline_block("smq.search.equal");
    llvm::BasicBlock* found_block = fb.inline_block("smq.search.found");
    llvm::BasicBlock* next_block = fb.inline_block("smq.search.next");
    llvm::BasicBlock* done_block = fb.inline_block("smq.search.done");
    fb.builder.CreateBr(cond_block);
    fb.builder.SetInsertPoint(cond_block);
    llvm::Value* index =
        fb.builder.CreateLoad(i64_type, index_slot, fb.temp_name("smq.search.index"));
    fb.builder.CreateCondBr(
        fb.builder.CreateICmpSLT(index, length, fb.temp_name("smq.search.within")),
        body_block, done_block);
    fb.builder.SetInsertPoint(body_block);
    llvm::Value* candidate_key =
        slot_at(fb, data, index, stride, "smq.search.slot");
    llvm::Value* candidate_hash =
        load_stored_hash(fb, candidate_key, slot);
    fb.builder.CreateCondBr(
        fb.builder.CreateICmpEQ(
            candidate_hash, key_hash, fb.temp_name("smq.search.hash.eq")),
        equal_block, next_block);
    fb.builder.SetInsertPoint(equal_block);
    llvm::Value* equal =
        fb.emit_equal_values(candidate_key, key_address, key_type);
    fb.builder.CreateCondBr(equal, found_block, next_block);
    fb.builder.SetInsertPoint(found_block);
    fb.builder.CreateStore(fb.builder.getTrue(), found_slot);
    llvm::Value* found_index =
        fb.builder.CreateLoad(i64_type, index_slot, fb.temp_name("smq.search.found.index"));
    fb.builder.CreateStore(found_index, result_slot);
    fb.builder.CreateBr(done_block);
    fb.builder.SetInsertPoint(next_block);
    llvm::Value* current =
        fb.builder.CreateLoad(i64_type, index_slot, fb.temp_name("smq.search.current"));
    fb.builder.CreateStore(
        fb.builder.CreateAdd(
            current, fb.builder.getInt64(1), fb.temp_name("smq.search.next.index")),
        index_slot);
    fb.builder.CreateBr(cond_block);
    fb.builder.SetInsertPoint(done_block);
    SearchOutcome outcome;
    outcome.found =
        fb.builder.CreateLoad(i1_type, found_slot, fb.temp_name("smq.search.found.value"));
    outcome.index =
        fb.builder.CreateLoad(i64_type, result_slot, fb.temp_name("smq.search.index.value"));
    return outcome;
}

} // namespace

llvm::Value* FunctionBuilder::emit_hash_value(
    llvm::Value* address, std::string_view type_text) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    if (const LirFunction* decl =
            direct_handwritten_hash(module_builder.program, target)) {
        return call_manual_contract(*this, decl, {address}, "hash.manual");
    }
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    if (target == "Unit") {
        // Builtin Unit Hash (ratified design decision, 2026-12-24): one fixed
        // constant for every Unit value. The address is never
        // loaded -- Unit is zero-size and its slot is a dummy
        // byte whose contents mean nothing.
        return builder.getInt64(static_cast<std::int64_t>(
            0x9e3779b97f4a7c15ULL));
    }
    if (const DirectTypeInfo zero = type_info(target);
        zero.kind == DirectTypeKind::Shape && direct_is_zero_size(zero)) {
        // Derived Hash on a zero-size shape (ratified design decision,
        // 2026-12-25): an empty shape, a shape of only
        // zero-size fields, or a generic instantiation of
        // those has exactly one value, so its hash is the
        // same fixed constant as Unit and the address is
        // never loaded -- the dummy slot byte is not a value.
        // A hand-written Hash was dispatched above and wins.
        return builder.getInt64(static_cast<std::int64_t>(
            0x9e3779b97f4a7c15ULL));
    }
    if (target == "Bool" || target == "Char" ||
        is_direct_integer_type(target)) {
        llvm::Value* value = load_from(address, target, temp_name("hash.value"));
        const unsigned width = direct_integer_bit_width(target);
        llvm::Value* widened = nullptr;
        if (target == "Bool") {
            widened = builder.CreateZExt(value, i64_type, temp_name("hash.wide"));
        } else if (width > 64) {
            // Fold both halves: equal 128-bit values fold equal,
            // and values differing only above bit 63 differ here.
            llvm::Value* low = builder.CreateTrunc(
                value, i64_type, temp_name("hash.low"));
            llvm::Value* high = builder.CreateTrunc(
                builder.CreateLShr(
                    value,
                    llvm::ConstantInt::get(value->getType(), 64),
                    temp_name("hash.high.shift")),
                i64_type, temp_name("hash.high"));
            widened = builder.CreateXor(low, high, temp_name("hash.folded"));
        } else if (width == 64) {
            widened = value;
        } else if (is_signed_direct_integer_type(target)) {
            widened = builder.CreateSExt(value, i64_type, temp_name("hash.wide"));
        } else {
            widened = builder.CreateZExt(value, i64_type, temp_name("hash.wide"));
        }
        return mix64(
            *this,
            builder.CreateAdd(
                widened,
                builder.getInt64(static_cast<std::int64_t>(
                    0x9e3779b97f4a7c15ULL)),
                temp_name("hash.seeded")));
    }
    if (target == "Str" || target == "String") {
        // FNV-1a over the exact bytes, length folded in at the
        // end: equal text hashes equal, and the search's
        // equality check still decides every candidate.
        llvm::Value* data = load_header_field(*this, address, 0,
            llvm::PointerType::getUnqual(module_builder.context),
            "hash.text.data");
        llvm::Value* length =
            load_header_field(*this, address, 1, i64_type, "hash.text.len");
        llvm::Value* state_slot =
            create_entry_alloca(i64_type, 8, temp_name("hash.text.state.addr"));
        llvm::Value* index_slot =
            create_entry_alloca(i64_type, 8, temp_name("hash.text.index.addr"));
        builder.CreateStore(
            builder.getInt64(static_cast<std::int64_t>(
                0xcbf29ce484222325ULL)),
            state_slot);
        builder.CreateStore(builder.getInt64(0), index_slot);
        llvm::BasicBlock* cond_block = inline_block("hash.text.cond");
        llvm::BasicBlock* body_block = inline_block("hash.text.body");
        llvm::BasicBlock* done_block = inline_block("hash.text.done");
        builder.CreateBr(cond_block);
        builder.SetInsertPoint(cond_block);
        llvm::Value* index =
            builder.CreateLoad(i64_type, index_slot, temp_name("hash.text.index"));
        builder.CreateCondBr(
            builder.CreateICmpSLT(index, length, temp_name("hash.text.more")),
            body_block, done_block);
        builder.SetInsertPoint(body_block);
        llvm::Value* byte_ptr = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), data, {index},
            temp_name("hash.text.byte.ptr"));
        llvm::LoadInst* byte = builder.CreateLoad(
            llvm::Type::getInt8Ty(module_builder.context), byte_ptr,
            temp_name("hash.text.byte"));
        byte->setAlignment(llvm::Align(1));
        llvm::Value* state =
            builder.CreateLoad(i64_type, state_slot, temp_name("hash.text.state"));
        llvm::Value* mixed = builder.CreateMul(
            builder.CreateXor(
                state,
                builder.CreateZExt(byte, i64_type, temp_name("hash.text.byte.wide")),
                temp_name("hash.text.xor")),
            builder.getInt64(static_cast<std::int64_t>(0x100000001b3ULL)),
            temp_name("hash.text.next.state"));
        builder.CreateStore(mixed, state_slot);
        builder.CreateStore(
            builder.CreateAdd(index, builder.getInt64(1),
                              temp_name("hash.text.next.index")),
            index_slot);
        builder.CreateBr(cond_block);
        builder.SetInsertPoint(done_block);
        llvm::Value* final_state =
            builder.CreateLoad(i64_type, state_slot, temp_name("hash.text.final"));
        return mix64(
            *this,
            builder.CreateXor(final_state, length, temp_name("hash.text.seeded")));
    }
    const DirectTypeInfo info = type_info(target);
    if (info.kind == DirectTypeKind::Shape) {
        // Derived: field hashes combined in declaration order
        // (boost hash_combine), seeded with the field count so
        // shapes of different arity do not alias by prefix.
        llvm::Value* combined = builder.CreateAdd(
            builder.getInt64(static_cast<std::int64_t>(
                0xcbf29ce484222325ULL)),
            builder.getInt64(static_cast<std::int64_t>(info.fields.size())),
            temp_name("hash.shape.seed"));
        for (std::size_t i = 0; i < info.fields.size(); ++i) {
            llvm::Value* field = builder.CreateInBoundsGEP(
                abi_type(target), address,
                {builder.getInt32(0),
                 builder.getInt32(static_cast<unsigned>(i))},
                temp_name("hash.shape.field.ptr"));
            llvm::Value* field_hash = emit_hash_value(field, info.fields[i].type);
            llvm::Value* shifted = builder.CreateAdd(
                builder.CreateShl(combined, builder.getInt64(6),
                                  temp_name("hash.shape.shl")),
                builder.CreateLShr(combined, builder.getInt64(2),
                                   temp_name("hash.shape.shr")),
                temp_name("hash.shape.shifted"));
            combined = builder.CreateXor(
                combined,
                builder.CreateAdd(
                    field_hash,
                    builder.CreateAdd(
                        builder.getInt64(static_cast<std::int64_t>(
                            0x9e3779b97f4a7c15ULL)),
                        shifted, temp_name("hash.shape.salted")),
                    temp_name("hash.shape.field.salted")),
                temp_name("hash.shape.combined"));
        }
        return mix64(*this, combined);
    }
    throw std::runtime_error(
        "internal compiler error: Hash.hash on type '" + target +
        "' reached native code generation outside the admitted "
        "surface (direct_hash_supported).");
}

llvm::Value* FunctionBuilder::emit_equal_values(
    llvm::Value* left_address, llvm::Value* right_address,
    std::string_view type_text) {
    const std::string target =
        strip_direct_ref(normalize_direct_type(type_text));
    if (const LirFunction* decl =
            direct_handwritten_equal(module_builder.program, target)) {
        return call_manual_contract(
            *this, decl, {left_address, right_address}, "equal.manual");
    }
    if (target == "Unit") {
        // Builtin Unit Equal (ratified design decision, 2026-12-24): always true;
        // neither zero-size operand address is loaded.
        return builder.getTrue();
    }
    if (const DirectTypeInfo zero = type_info(target);
        zero.kind == DirectTypeKind::Shape && direct_is_zero_size(zero)) {
        // Derived Equal on a zero-size shape (ratified design decision,
        // 2026-12-25): always true, like Unit; neither dummy
        // slot byte is loaded. A hand-written Equal was
        // dispatched above and wins.
        return builder.getTrue();
    }
    if (target == "Bool" || target == "Char" ||
        is_direct_integer_type(target)) {
        llvm::Value* left = load_from(left_address, target, temp_name("equal.left"));
        llvm::Value* right =
            load_from(right_address, target, temp_name("equal.right"));
        return builder.CreateICmpEQ(left, right, temp_name("equal.scalar"));
    }
    if (target == "Str" || target == "String") {
        // Exact bytes through the runtime slice equality; a
        // String header's {ptr, len} prefix is the same slice,
        // rebuilt here so the runtime never reads the capacity.
        const auto slice_of = [&](llvm::Value* address, const char* name) {
            auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
            llvm::Value* data = load_header_field(
                *this, address, 0,
                llvm::PointerType::getUnqual(module_builder.context),
                (std::string(name) + ".data").c_str());
            llvm::Value* length = load_header_field(
                *this, address, 1, i64_type,
                (std::string(name) + ".len").c_str());
            llvm::Value* slot = create_entry_alloca(
                module_builder.slice_type, 8, temp_name(std::string(name) + ".addr"));
            llvm::Value* base = builder.CreateInsertValue(
                llvm::PoisonValue::get(module_builder.slice_type), data, {0},
                temp_name(std::string(name) + ".base"));
            llvm::Value* slice = builder.CreateInsertValue(
                base, length, {1}, temp_name(name));
            store_to_align(slot, "Str", 8, slice);
            return slot;
        };
        return builder.CreateCall(
            module_builder.str_eq_function(),
            {slice_of(left_address, "equal.text.left"),
             slice_of(right_address, "equal.text.right")},
            temp_name("equal.text"));
    }
    const DirectTypeInfo info = type_info(target);
    if (info.kind == DirectTypeKind::Shape) {
        // Derived: fieldwise in declaration order, short-
        // circuiting on the first unequal field so a later
        // field's hand-written Equal never runs needlessly.
        auto* i1_type = llvm::Type::getInt1Ty(module_builder.context);
        llvm::Value* result_slot =
            create_entry_alloca(i1_type, 1, temp_name("equal.shape.result.addr"));
        builder.CreateStore(builder.getTrue(), result_slot);
        llvm::BasicBlock* done_block = inline_block("equal.shape.done");
        llvm::BasicBlock* false_block = inline_block("equal.shape.false");
        for (std::size_t i = 0; i < info.fields.size(); ++i) {
            llvm::Value* left_field = builder.CreateInBoundsGEP(
                abi_type(target), left_address,
                {builder.getInt32(0),
                 builder.getInt32(static_cast<unsigned>(i))},
                temp_name("equal.shape.left.field.ptr"));
            llvm::Value* right_field = builder.CreateInBoundsGEP(
                abi_type(target), right_address,
                {builder.getInt32(0),
                 builder.getInt32(static_cast<unsigned>(i))},
                temp_name("equal.shape.right.field.ptr"));
            llvm::Value* field_equal = emit_equal_values(
                left_field, right_field, info.fields[i].type);
            llvm::BasicBlock* next_block = inline_block("equal.shape.next");
            builder.CreateCondBr(field_equal, next_block, false_block);
            builder.SetInsertPoint(next_block);
            if (i + 1 == info.fields.size()) {
                builder.CreateBr(done_block);
            }
        }
        if (info.fields.empty()) {
            builder.CreateBr(done_block);
        }
        builder.SetInsertPoint(false_block);
        builder.CreateStore(builder.getFalse(), result_slot);
        builder.CreateBr(done_block);
        builder.SetInsertPoint(done_block);
        return builder.CreateLoad(
            i1_type, result_slot, temp_name("equal.shape.result"));
    }
    throw std::runtime_error(
        "internal compiler error: Equal.equal on type '" + target +
        "' reached native code generation outside the admitted "
        "surface (direct_equal_supported).");
}

void FunctionBuilder::build_smq_builtin(
    const LirCallInst& call, const std::string& tag) {
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
    auto* i1_type = llvm::Type::getInt1Ty(module_builder.context);
    const auto bind_value = [&](llvm::Value* value) {
        if (call.result.has_value()) {
            values_by_identity[*call.result] = value;
            addresses_by_identity.erase(*call.result);
        }
    };
    const auto bind_address = [&](llvm::Value* address) {
        if (call.result.has_value()) {
            addresses_by_identity[*call.result] = address;
            values_by_identity.erase(*call.result);
        }
    };
    if (tag == "Hash.hash") {
        const LirValue& receiver = *call.builtinReceiver;
        llvm::Value* address = materialize_address(receiver, receiver.type);
        bind_value(emit_hash_value(address, receiver.type));
        return;
    }
    if (tag == "Equal.equal") {
        const LirValue& receiver = *call.builtinReceiver;
        llvm::Value* left = materialize_address(receiver, receiver.type);
        llvm::Value* right =
            materialize_address(call.args.front(), call.args.front().type);
        bind_value(emit_equal_values(left, right, receiver.type));
        return;
    }

    const bool is_set = tag.rfind("Set.", 0) == 0;
    const bool is_map = tag.rfind("Map.", 0) == 0;
    const std::string method = tag.substr(tag.find('.') + 1);

    if (method == "literal") {
        const DirectTypeInfo container = type_info(call.type);
        const std::string slot_type = container.element_type;
        const DirectTypeInfo slot = type_info(slot_type);
        const std::string key_type =
            is_map ? container.key_type : container.element_type;
        // Empty header first (one freeable byte, len == cap ==
        // 0, like the empty Vec literal), then each incoming
        // element/pair in order, exactly as sequential inserts:
        // the first occurrence of a key keeps its key and
        // position; a duplicate Set element is dropped exactly
        // once and never stored, while a duplicate Map pair
        // replaces the stored value in place (the old value and
        // the incoming key each drop exactly once).
        llvm::Value* header = create_entry_alloca(
            module_builder.buffer_type, 8,
            temp_name(call.result.has_value()
                          ? sanitize_local_name(*call.result) + ".smq.addr"
                          : "smq.literal.addr"));
        llvm::Value* data = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.string.alloc", pointer_type, {i64_type}),
            {builder.getInt64(1)}, temp_name("smq.literal.data"));
        llvm::Value* first = builder.CreateInsertValue(
            llvm::PoisonValue::get(module_builder.buffer_type), data, {0},
            temp_name("smq.literal.first"));
        llvm::Value* second = builder.CreateInsertValue(
            first, builder.getInt64(0), {1}, temp_name("smq.literal.second"));
        llvm::Value* empty = builder.CreateInsertValue(
            second, builder.getInt64(0), {2}, temp_name("smq.literal.empty"));
        store_to_align(header, call.type, 8, empty);
        const bool pair_form = !is_map || call.args.empty() ||
            strip_direct_ref(normalize_direct_type(call.args.front().type)) ==
                slot_type;
        const std::size_t incoming_count =
            is_map && !pair_form ? call.args.size() / 2 : call.args.size();
        for (std::size_t i = 0; i < incoming_count; ++i) {
            llvm::Value* incoming = nullptr;
            if (is_map && !pair_form) {
                incoming = create_entry_alloca(
                    abi_type(slot_type), slot.align_bytes,
                    temp_name("smq.literal.pair.addr"));
                const DirectTypeInfo pair = type_info(slot_type);
                for (std::size_t field = 0; field < 2; ++field) {
                    llvm::Value* field_ptr = builder.CreateInBoundsGEP(
                        abi_type(slot_type), incoming,
                        {builder.getInt32(0),
                         builder.getInt32(static_cast<unsigned>(field))},
                        temp_name("smq.literal.pair.field.ptr"));
                    llvm::Value* operand = materialize_for(
                        call.args[2 * i + field], pair.fields[field].type);
                    store_to_align(
                        field_ptr, pair.fields[field].type,
                        pair.fields[field].align_bytes, operand);
                }
            } else {
                incoming = materialize_address(call.args[i], slot_type);
            }
            llvm::Value* key_address = incoming;
            if (is_map) {
                key_address = builder.CreateInBoundsGEP(
                    abi_type(slot_type), incoming,
                    {builder.getInt32(0), builder.getInt32(0)},
                    temp_name("smq.literal.key.ptr"));
            }
            llvm::Value* key_hash = emit_hash_value(key_address, key_type);
            const SearchOutcome outcome = search_buffer(
                *this, header, slot_type, key_type, key_address, key_hash);
            llvm::BasicBlock* duplicate_block =
                inline_block("smq.literal.duplicate");
            llvm::BasicBlock* append_block = inline_block("smq.literal.append");
            llvm::BasicBlock* join_block = inline_block("smq.literal.join");
            builder.CreateCondBr(outcome.found, duplicate_block, append_block);
            builder.SetInsertPoint(duplicate_block);
            if (is_map) {
                // Sequential-insert semantics: the stored key
                // and position stay, the incoming value moves
                // in, and the old value (no caller receives it
                // from a literal) plus the incoming key each
                // drop exactly once.
                const DirectTypeInfo pair = type_info(slot_type);
                llvm::Value* stored_data = buffer_data(*this, header);
                llvm::Value* stored = slot_at(
                    *this, stored_data, outcome.index,
                    direct_hash_slot_stride(slot), "smq.literal.stored");
                llvm::Value* stored_value = builder.CreateInBoundsGEP(
                    abi_type(slot_type), stored,
                    {builder.getInt32(0), builder.getInt32(1)},
                    temp_name("smq.literal.stored.value.ptr"));
                llvm::Value* incoming_value = builder.CreateInBoundsGEP(
                    abi_type(slot_type), incoming,
                    {builder.getInt32(0), builder.getInt32(1)},
                    temp_name("smq.literal.incoming.value.ptr"));
                llvm::Value* new_value = load_from_align(
                    incoming_value, container.value_type,
                    pair.fields[1].align_bytes,
                    temp_name("smq.literal.new.value"));
                if (type_info(container.value_type).owned_drop) {
                    emit_owned_drop(container.value_type, stored_value);
                }
                store_to_align(
                    stored_value, container.value_type,
                    pair.fields[1].align_bytes, new_value);
                if (type_info(container.key_type).owned_drop) {
                    emit_owned_drop(container.key_type, key_address);
                }
            } else if (slot.owned_drop) {
                emit_owned_drop(slot_type, incoming);
            }
            builder.CreateBr(join_block);
            builder.SetInsertPoint(append_block);
            append_hashed_slot(*this, header, slot_type, incoming, key_hash);
            builder.CreateBr(join_block);
            builder.SetInsertPoint(join_block);
        }
        if (call.result.has_value()) {
            bind_address(header);
        } else if (container.owned_drop) {
            // An unbound literal still constructed its elements:
            // drop the whole container exactly once.
            emit_owned_drop(call.type, header);
        }
        return;
    }

    const LirValue& receiver = *call.builtinReceiver;
    const DirectTypeInfo container = type_info(
        strip_direct_ref(normalize_direct_type(receiver.type)));
    const std::string slot_type = container.element_type;
    const DirectTypeInfo slot = type_info(slot_type);
    const std::string key_type =
        is_map ? container.key_type : container.element_type;
    llvm::Value* header = materialize_address(receiver, receiver.type);

    if (tag == "Queue.push") {
        llvm::Value* destination = reserve_append_slot(
            *this, header, direct_slot_stride(slot), slot.align_bytes);
        llvm::Value* operand =
            materialize_for(call.args.front(), slot_type);
        store_to_align(destination, slot_type, slot.align_bytes, operand);
        commit_append(*this, header);
        return;
    }

    // Maybe-result operations share one result slot; an unbound
    // result is dropped here exactly once (nobody else can),
    // mirroring an unbound literal above.
    const auto maybe_slot = [&]() {
        return create_entry_alloca(
            abi_type(call.type), type_info(call.type).align_bytes,
            temp_name(call.result.has_value()
                          ? sanitize_local_name(*call.result) + ".smq.addr"
                          : "smq.unbound.addr"));
    };
    const auto finish_maybe = [&](llvm::Value* result_slot) {
        if (call.result.has_value()) {
            bind_address(result_slot);
        } else if (type_info(call.type).owned_drop) {
            emit_owned_drop(call.type, result_slot);
        }
    };
    const auto construct_some_value = [&](llvm::Value* result_slot,
                                          llvm::Value* value,
                                          const std::string& value_type) {
        const std::string name = temp_name("smq.some.value");
        values_by_identity[name] = value;
        construct_choice(
            result_slot, call.type, "Some", {LirValue{name, value_type, false}});
        values_by_identity.erase(name);
    };

    if (tag == "Queue.try_push") {
        // Cermin Vec.try_push: fallible reserve; None when the
        // element is stored, Some(value) back when allocation
        // fails, so the element is never lost or dropped here.
        llvm::Value* result_slot = maybe_slot();
        auto* pointer_type =
            llvm::PointerType::getUnqual(module_builder.context);
        auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);
        llvm::Value* destination = builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.vec.try_reserve", pointer_type,
                {pointer_type, i64_type, i64_type}),
            {header,
             builder.getInt64(
                 static_cast<std::int64_t>(direct_slot_stride(slot))),
             builder.getInt64(
                 static_cast<std::int64_t>(slot.align_bytes))},
            temp_name("queue.try_push.slot"));
        llvm::Value* has_slot = builder.CreateICmpNE(
            destination,
            llvm::ConstantPointerNull::get(
                llvm::PointerType::getUnqual(module_builder.context)),
            temp_name("queue.try_push.ok"));
        llvm::BasicBlock* stored_block = inline_block("queue.try_push.stored");
        llvm::BasicBlock* failed_block = inline_block("queue.try_push.failed");
        llvm::BasicBlock* join_block = inline_block("queue.try_push.join");
        builder.CreateCondBr(has_slot, stored_block, failed_block);
        builder.SetInsertPoint(stored_block);
        llvm::Value* operand =
            materialize_for(call.args.front(), slot_type);
        store_to_align(destination, slot_type, slot.align_bytes, operand);
        commit_append(*this, header);
        construct_choice(result_slot, call.type, "None", {});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(failed_block);
        construct_choice(result_slot, call.type, "Some", {call.args.front()});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        finish_maybe(result_slot);
        return;
    }

    if (tag == "Queue.pop") {
        llvm::Value* result_slot = maybe_slot();
        llvm::Value* length = buffer_len(*this, header);
        llvm::BasicBlock* some_block = inline_block("queue.pop.some");
        llvm::BasicBlock* none_block = inline_block("queue.pop.none");
        llvm::BasicBlock* join_block = inline_block("queue.pop.join");
        builder.CreateCondBr(
            builder.CreateICmpSGT(length, builder.getInt64(0),
                                  temp_name("queue.pop.nonempty")),
            some_block, none_block);
        builder.SetInsertPoint(some_block);
        llvm::Value* data = buffer_data(*this, header);
        llvm::Value* front = slot_at(*this, data, builder.getInt64(0),
                                     direct_slot_stride(slot), "queue.pop.slot");
        llvm::Value* value = load_from_align(
            front, slot_type, slot.align_bytes, temp_name("queue.pop.value"));
        // FIFO: the front moves to the caller, the rest shift
        // down preserving order; nothing is dropped here.
        shift_remove(*this, header, slot_type, builder.getInt64(0), false);
        construct_some_value(result_slot, value, slot_type);
        builder.CreateBr(join_block);
        builder.SetInsertPoint(none_block);
        construct_choice(result_slot, call.type, "None", {});
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        finish_maybe(result_slot);
        return;
    }

    if (tag == "Set.insert" || tag == "Map.insert") {
        // Prepare the incoming element/pair in one slot so the
        // duplicate path drops exactly what would have been
        // stored (Set: the element; Map: the incoming key,
        // with its value replacing the old one).
        llvm::Value* incoming = nullptr;
        if (is_set) {
            incoming = materialize_address(call.args.front(), slot_type);
        } else if (call.args.size() == 1) {
            incoming = materialize_address(call.args.front(), slot_type);
        } else {
            incoming = create_entry_alloca(
                abi_type(slot_type), slot.align_bytes,
                temp_name("map.insert.pair.addr"));
            const DirectTypeInfo pair = type_info(slot_type);
            for (std::size_t field = 0; field < 2; ++field) {
                llvm::Value* field_ptr = builder.CreateInBoundsGEP(
                    abi_type(slot_type), incoming,
                    {builder.getInt32(0),
                     builder.getInt32(static_cast<unsigned>(field))},
                    temp_name("map.insert.pair.field.ptr"));
                llvm::Value* operand =
                    materialize_for(call.args[field], pair.fields[field].type);
                store_to_align(
                    field_ptr, pair.fields[field].type,
                    pair.fields[field].align_bytes, operand);
            }
        }
        llvm::Value* key_address = incoming;
        if (is_map) {
            key_address = builder.CreateInBoundsGEP(
                abi_type(slot_type), incoming,
                {builder.getInt32(0), builder.getInt32(0)},
                temp_name("map.insert.key.ptr"));
        }
        llvm::Value* key_hash = emit_hash_value(key_address, key_type);
        const SearchOutcome outcome = search_buffer(
            *this, header, slot_type, key_type, key_address, key_hash);
        llvm::BasicBlock* found_block = inline_block("smq.insert.found");
        llvm::BasicBlock* append_block = inline_block("smq.insert.append");
        llvm::BasicBlock* join_block = inline_block("smq.insert.join");
        if (is_set) {
            llvm::Value* result_slot = create_entry_alloca(
                i1_type, 1, temp_name("set.insert.result.addr"));
            builder.CreateCondBr(outcome.found, found_block, append_block);
            builder.SetInsertPoint(found_block);
            if (slot.owned_drop) {
                emit_owned_drop(slot_type, incoming);
            }
            builder.CreateStore(builder.getFalse(), result_slot);
            builder.CreateBr(join_block);
            builder.SetInsertPoint(append_block);
            append_hashed_slot(*this, header, slot_type, incoming, key_hash);
            builder.CreateStore(builder.getTrue(), result_slot);
            builder.CreateBr(join_block);
            builder.SetInsertPoint(join_block);
            bind_value(builder.CreateLoad(
                i1_type, result_slot, temp_name("set.insert.result")));
            return;
        }
        llvm::Value* result_slot = maybe_slot();
        builder.CreateCondBr(outcome.found, found_block, append_block);
        builder.SetInsertPoint(found_block);
        {
            // Replace in place: position and stored key stay,
            // the old value moves to the caller, the incoming
            // value moves in, and the incoming key drops
            // exactly once.
            const DirectTypeInfo pair = type_info(slot_type);
            llvm::Value* data = buffer_data(*this, header);
            llvm::Value* stored = slot_at(
                *this, data, outcome.index, direct_hash_slot_stride(slot),
                "map.insert.stored");
            llvm::Value* stored_value = builder.CreateInBoundsGEP(
                abi_type(slot_type), stored,
                {builder.getInt32(0), builder.getInt32(1)},
                temp_name("map.insert.stored.value.ptr"));
            llvm::Value* old_value = load_from_align(
                stored_value, container.value_type,
                pair.fields[1].align_bytes, temp_name("map.insert.old"));
            llvm::Value* incoming_value_ptr = builder.CreateInBoundsGEP(
                abi_type(slot_type), incoming,
                {builder.getInt32(0), builder.getInt32(1)},
                temp_name("map.insert.incoming.value.ptr"));
            llvm::Value* new_value = load_from_align(
                incoming_value_ptr, container.value_type,
                pair.fields[1].align_bytes, temp_name("map.insert.new"));
            store_to_align(
                stored_value, container.value_type,
                pair.fields[1].align_bytes, new_value);
            if (type_info(container.key_type).owned_drop) {
                emit_owned_drop(container.key_type, key_address);
            }
            construct_some_value(result_slot, old_value, container.value_type);
        }
        builder.CreateBr(join_block);
        builder.SetInsertPoint(append_block);
        {
            append_hashed_slot(*this, header, slot_type, incoming, key_hash);
            construct_choice(result_slot, call.type, "None", {});
        }
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        finish_maybe(result_slot);
        return;
    }

    // Searching reads/removals: contains, get, get_mut,
    // remove. The key argument is borrowed read-only;
    // nothing about it is dropped here, and the stored key
    // and its hash are never written by any of these.
    if (method != "contains" && method != "get" &&
        method != "get_mut" && method != "remove") {
        throw std::runtime_error(
            "internal compiler error: unsupported builtin reached "
            "native code generation: '" + tag + "'.");
    }
    const LirValue& key_arg = call.args.front();
    llvm::Value* key_address = materialize_address(key_arg, key_arg.type);
    llvm::Value* key_hash = emit_hash_value(key_address, key_type);
    const SearchOutcome outcome = search_buffer(
        *this, header, slot_type, key_type, key_address, key_hash);
    if (method == "contains") {
        bind_value(outcome.found);
        return;
    }
    llvm::BasicBlock* found_block = inline_block("smq.search.op.found");
    llvm::BasicBlock* missing_block = inline_block("smq.search.op.missing");
    llvm::BasicBlock* join_block = inline_block("smq.search.op.join");
    if (tag == "Set.remove") {
        llvm::Value* result_slot = create_entry_alloca(
            i1_type, 1, temp_name("set.remove.result.addr"));
        builder.CreateCondBr(outcome.found, found_block, missing_block);
        builder.SetInsertPoint(found_block);
        {
            llvm::Value* data = buffer_data(*this, header);
            llvm::Value* stored = slot_at(
                *this, data, outcome.index, direct_hash_slot_stride(slot),
                "set.remove.slot");
            if (slot.owned_drop) {
                emit_owned_drop(slot_type, stored);
            }
            shift_remove(*this, header, slot_type, outcome.index, true);
            builder.CreateStore(builder.getTrue(), result_slot);
        }
        builder.CreateBr(join_block);
        builder.SetInsertPoint(missing_block);
        builder.CreateStore(builder.getFalse(), result_slot);
        builder.CreateBr(join_block);
        builder.SetInsertPoint(join_block);
        bind_value(builder.CreateLoad(
            i1_type, result_slot, temp_name("set.remove.result")));
        return;
    }
    llvm::Value* result_slot = maybe_slot();
    builder.CreateCondBr(outcome.found, found_block, missing_block);
    builder.SetInsertPoint(found_block);
    {
        const DirectTypeInfo pair = type_info(slot_type);
        llvm::Value* data = buffer_data(*this, header);
        llvm::Value* stored = slot_at(
            *this, data, outcome.index, direct_hash_slot_stride(slot),
            "map.search.stored");
        llvm::Value* value_ptr = builder.CreateInBoundsGEP(
            abi_type(slot_type), stored,
            {builder.getInt32(0), builder.getInt32(1)},
            temp_name("map.search.value.ptr"));
        if (tag == "Map.get" || tag == "Map.get_mut") {
            // Maybe[ref V] / Maybe[ref mut V]: the borrow names
            // the stored pair's value inside the owner's
            // buffer. The search is the same one `get` runs
            // (stored-hash filter, Equal decides, insertion
            // order untouched); only the borrow kind differs,
            // and exclusivity was proven by the borrow
            // checker, so writing through the address cannot
            // alias another live view or move the buffer.
            const bool mutable_borrow = tag == "Map.get_mut";
            const std::string name = temp_name(
                mutable_borrow ? "map.get_mut.value" : "map.get.value");
            addresses_by_identity[name] = value_ptr;
            construct_choice(
                result_slot, call.type, "Some",
                {LirValue{name,
                          std::string(mutable_borrow ? "ref mut "
                                                     : "ref ") +
                              container.value_type,
                          false}});
            addresses_by_identity.erase(name);
        } else {
            // Map.remove: the value moves to the caller, the
            // key drops exactly once, later pairs shift down
            // preserving order.
            llvm::Value* value = load_from_align(
                value_ptr, container.value_type, pair.fields[1].align_bytes,
                temp_name("map.remove.value"));
            if (type_info(container.key_type).owned_drop) {
                llvm::Value* stored_key = builder.CreateInBoundsGEP(
                    abi_type(slot_type), stored,
                    {builder.getInt32(0), builder.getInt32(0)},
                    temp_name("map.remove.key.ptr"));
                emit_owned_drop(container.key_type, stored_key);
            }
            shift_remove(*this, header, slot_type, outcome.index, true);
            construct_some_value(result_slot, value, container.value_type);
        }
    }
    builder.CreateBr(join_block);
    builder.SetInsertPoint(missing_block);
    construct_choice(result_slot, call.type, "None", {});
    builder.CreateBr(join_block);
    builder.SetInsertPoint(join_block);
    finish_maybe(result_slot);
}

} // namespace claw::codegen::direct
