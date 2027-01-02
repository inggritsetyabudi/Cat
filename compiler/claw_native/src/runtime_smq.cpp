#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>

#include <cstdint>

namespace claw::native::runtime::detail {
namespace {

llvm::Constant* i64(RuntimeIr& rt, std::int64_t value) {
    return llvm::ConstantInt::get(rt.i64Ty, static_cast<std::uint64_t>(value));
}

llvm::Value* nullPtr(RuntimeIr& rt) {
    return llvm::ConstantPointerNull::get(rt.ptrTy);
}

// Hashed header fields: 0 data, 1 live (the len() count),
// 2 cap, 3 used (dense slots appended since the last
// compaction, holes included), 4 first_live.
llvm::Value* fieldPtr(RuntimeIr& rt, llvm::Value* buffer, unsigned index) {
    return rt.builder.CreateStructGEP(rt.hashedBufferTy, buffer, index);
}

llvm::Value* loadField(RuntimeIr& rt, llvm::Value* buffer, unsigned index) {
    return rt.builder.CreateLoad(rt.i64Ty, fieldPtr(rt, buffer, index));
}

void storeField(RuntimeIr& rt, llvm::Value* buffer, unsigned index,
                llvm::Value* value) {
    rt.builder.CreateStore(value, fieldPtr(rt, buffer, index));
}

llvm::Value* loadData(RuntimeIr& rt, llvm::Value* buffer) {
    return rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, buffer, 0));
}

// Index table base: immediately behind the dense slots, inside
// the same allocation. The dense stride is a multiple of the
// slot alignment (at least eight), so the table stays
// eight-aligned.
llvm::Value* indexBase(RuntimeIr& rt, llvm::Value* data, llvm::Value* cap,
                       llvm::Value* stride) {
    return rt.builder.CreateInBoundsGEP(
        rt.i8Ty, data, {rt.builder.CreateMul(cap, stride)});
}

llvm::Value* slotPtr(RuntimeIr& rt, llvm::Value* data, llvm::Value* index,
                     llvm::Value* stride) {
    return rt.builder.CreateInBoundsGEP(
        rt.i8Ty, data, {rt.builder.CreateMul(index, stride)});
}

// The stored hash trailing a dense slot doubles as the hole
// marker: a live slot stores hash | 2^63 (codegen forces the
// sign bit at insertion; the bucket uses the low bits and the
// index tag the high 32, both consistently forced, so search
// compares against the equally forced probe hash), and a hole
// stores 0. No extra state byte, and a zero-size element's
// dummy slot byte is never the marker.
llvm::Value* loadStoredHash(RuntimeIr& rt, llvm::Value* data,
                            llvm::Value* index, llvm::Value* stride,
                            llvm::Value* hashOffset) {
    return rt.builder.CreateLoad(
        rt.i64Ty,
        rt.builder.CreateInBoundsGEP(
            rt.i8Ty, slotPtr(rt, data, index, stride), {hashOffset}));
}

llvm::Value* slotIsLive(RuntimeIr& rt, llvm::Value* data, llvm::Value* index,
                        llvm::Value* stride, llvm::Value* hashOffset) {
    return rt.builder.CreateICmpSLT(
        loadStoredHash(rt, data, index, stride, hashOffset), i64(rt, 0));
}

} // namespace

// Set/Map dense berlubang + hybrid hash index (i46 index,
// i48 holes; ratified representation decision 2026-12-28).
// The header is {ptr, live, cap, used, first_live}: live is
// the len() count, cap the dense capacity (a power of two,
// 0 for the empty one-byte allocation), used the dense slots
// appended since the last compaction (holes included), and
// first_live the first live slot (== used when live == 0
// before compaction). Dense slots [first_live, used) hold
// live entries and holes in first-insertion order; a live
// slot trails its stored key hash with the sign bit forced
// (see loadStoredHash), a hole trails 0. Behind the dense
// slots, in the same single allocation, sits an
// open-addressing index of 2*cap i64 entries naming live
// dense indices only (0 empty, else (tag << 32) |
// (dense_index + 1), tag the forced hash's high 32 bits):
// a probe compares the tag, then the full forced stored
// hash, and codegen's Equal decides, so collisions
// (including a constant hand-written Hash, one long cluster)
// can never produce a false hit, and exact-hash candidates
// keep first-insertion probe order because every rebuild
// inserts in dense order and removal's backward-shift
// deletion preserves cluster order. The stored hash is
// written once at insertion and never recomputed from a
// stored key, so a hand-written Hash runs once per
// operation, on the probe/incoming key only.
//
// Removal is O(1) amortized under a healthy hash: delete the
// index entry by backward shift (no tombstones), mark the
// hole, live -= 1, advance first_live past any hole prefix
// (each slot is passed once between compactions, so taking
// the first entry repeatedly never rescans holes), and
// compact only when holes > live -- checked on remove, and
// on an append that finds used == cap. Compaction moves the
// live slots down in insertion order (bitwise, no clone and
// no drop; the removed key/value were already dropped or
// moved out directly by the caller), sets used = live and
// first_live = 0, shrinks an oversized cap (cap > 4*live
// reallocs down to the smallest power of two >= max(4,
// 2*live), keeping append headroom; a failed shrink keeps the old allocation and cap,
// still correct), and rebuilds the index from the stored
// hashes. The triggering remove itself is O(used + cap) =
// O(live); between compactions at least live/2 net removals
// must accumulate holes past live, and growth doubles cap
// only when used == cap with holes <= live (live >= cap/2),
// so compaction, rebuild, shrink, and growth are all
// amortized O(1) per insert/remove and cap stays O(live).
// At every operation boundary holes <= live, so scan and
// drop walk at most 2*live slots and skip holes (drop in
// reverse live order). No borrow can be live across a
// compaction: insert/remove need the exclusive owner, and a
// live scan/get/get_mut borrow rejects them in check
// (CAT0202), so no ref ever names a moved slot. Dense
// indices fit the entry's low 32 bits because growth
// refuses a cap above INT32_MAX -- the dense allocation
// alone would be tens of gigabytes by then -- with the same
// collection OOM abort as every infallible growth.
void addSmqDefinitions(RuntimeIr& rt) {
    // internal index_insert(data, cap, stride, dense_index,
    // hash): linear-probe from hash & (2*cap - 1) to the first
    // empty entry and store the tagged entry. The caller
    // proves the key is absent and the load factor bound.
    auto* insertFn = rt.defineInternal(
        "claw.runtime.internal.smq_index_insert", rt.voidTy,
        {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty, rt.i64Ty});
    {
        auto* data = insertFn->getArg(0);
        auto* cap = insertFn->getArg(1);
        auto* stride = insertFn->getArg(2);
        auto* denseIndex = insertFn->getArg(3);
        auto* hash = insertFn->getArg(4);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", insertFn);
        auto* cond = llvm::BasicBlock::Create(rt.context, "cond", insertFn);
        auto* body = llvm::BasicBlock::Create(rt.context, "body", insertFn);
        auto* store = llvm::BasicBlock::Create(rt.context, "store", insertFn);
        rt.builder.SetInsertPoint(entry);
        auto* base = indexBase(rt, data, cap, stride);
        auto* mask = rt.builder.CreateSub(
            rt.builder.CreateMul(cap, i64(rt, 2)), i64(rt, 1));
        auto* bucketSlot = rt.builder.CreateAlloca(rt.i64Ty);
        rt.builder.CreateStore(rt.builder.CreateAnd(hash, mask), bucketSlot);
        rt.builder.CreateBr(cond);
        rt.builder.SetInsertPoint(cond);
        auto* bucket = rt.builder.CreateLoad(rt.i64Ty, bucketSlot);
        auto* entryPtr = rt.builder.CreateInBoundsGEP(rt.i64Ty, base, {bucket});
        auto* current = rt.builder.CreateLoad(rt.i64Ty, entryPtr);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(current, i64(rt, 0)), store, body);
        rt.builder.SetInsertPoint(body);
        rt.builder.CreateStore(
            rt.builder.CreateAnd(
                rt.builder.CreateAdd(bucket, i64(rt, 1)), mask),
            bucketSlot);
        rt.builder.CreateBr(cond);
        rt.builder.SetInsertPoint(store);
        auto* tag = rt.builder.CreateAnd(
            hash,
            i64(rt, static_cast<std::int64_t>(0xffffffff00000000ULL)));
        rt.builder.CreateStore(
            rt.builder.CreateOr(
                tag, rt.builder.CreateAdd(denseIndex, i64(rt, 1))),
            entryPtr);
        rt.builder.CreateRetVoid();
    }

    // claw.runtime.smq.reindex(buffer, stride, hash_offset):
    // zero the index and reinsert every live dense slot by its
    // stored hash, in dense (insertion) order, skipping holes.
    // A cap-0 empty container has no index yet and is a no-op.
    auto* reindexFn = rt.defineRuntime(
        "claw.runtime.smq.reindex", rt.voidTy,
        {rt.ptrTy, rt.i64Ty, rt.i64Ty});
    {
        auto* buffer = reindexFn->getArg(0);
        auto* stride = reindexFn->getArg(1);
        auto* hashOffset = reindexFn->getArg(2);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", reindexFn);
        auto* zeroCond =
            llvm::BasicBlock::Create(rt.context, "zero.cond", reindexFn);
        auto* zeroBody =
            llvm::BasicBlock::Create(rt.context, "zero.body", reindexFn);
        auto* fillCond =
            llvm::BasicBlock::Create(rt.context, "fill.cond", reindexFn);
        auto* fillBody =
            llvm::BasicBlock::Create(rt.context, "fill.body", reindexFn);
        auto* fillInsert =
            llvm::BasicBlock::Create(rt.context, "fill.insert", reindexFn);
        auto* fillNext =
            llvm::BasicBlock::Create(rt.context, "fill.next", reindexFn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", reindexFn);
        rt.builder.SetInsertPoint(entry);
        auto* cap = loadField(rt, buffer, 2);
        auto* used = loadField(rt, buffer, 3);
        auto* first = loadField(rt, buffer, 4);
        auto* data = loadData(rt, buffer);
        auto* base = indexBase(rt, data, cap, stride);
        auto* indexCap = rt.builder.CreateMul(cap, i64(rt, 2));
        auto* zeroSlot = rt.builder.CreateAlloca(rt.i64Ty);
        auto* fillSlot = rt.builder.CreateAlloca(rt.i64Ty);
        rt.builder.CreateStore(i64(rt, 0), zeroSlot);
        rt.builder.CreateStore(first, fillSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(cap, i64(rt, 0)), zeroCond, done);
        rt.builder.SetInsertPoint(zeroCond);
        auto* zeroCursor = rt.builder.CreateLoad(rt.i64Ty, zeroSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(zeroCursor, indexCap), zeroBody,
            fillCond);
        rt.builder.SetInsertPoint(zeroBody);
        rt.builder.CreateStore(
            i64(rt, 0),
            rt.builder.CreateInBoundsGEP(rt.i64Ty, base, {zeroCursor}));
        rt.builder.CreateStore(
            rt.builder.CreateAdd(zeroCursor, i64(rt, 1)), zeroSlot);
        rt.builder.CreateBr(zeroCond);
        rt.builder.SetInsertPoint(fillCond);
        auto* fillCursor = rt.builder.CreateLoad(rt.i64Ty, fillSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(fillCursor, used), fillBody, done);
        rt.builder.SetInsertPoint(fillBody);
        rt.builder.CreateCondBr(
            slotIsLive(rt, data, fillCursor, stride, hashOffset),
            fillInsert, fillNext);
        rt.builder.SetInsertPoint(fillInsert);
        auto* hash = loadStoredHash(rt, data, fillCursor, stride, hashOffset);
        rt.builder.CreateCall(
            insertFn, {data, cap, stride, fillCursor, hash});
        rt.builder.CreateBr(fillNext);
        rt.builder.SetInsertPoint(fillNext);
        rt.builder.CreateStore(
            rt.builder.CreateAdd(
                rt.builder.CreateLoad(rt.i64Ty, fillSlot), i64(rt, 1)),
            fillSlot);
        rt.builder.CreateBr(fillCond);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }

    // claw.runtime.smq.index_insert(buffer, stride,
    // dense_index, hash): publish one freshly appended dense
    // slot in the index. Codegen calls it after commit, with
    // the slot and its stored hash already written.
    {
        auto* fn = rt.defineRuntime(
            "claw.runtime.smq.index_insert", rt.voidTy,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty});
        rt.builder.SetInsertPoint(
            llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* buffer = fn->getArg(0);
        rt.builder.CreateCall(
            insertFn,
            {loadData(rt, buffer), loadField(rt, buffer, 2), fn->getArg(1),
             fn->getArg(2), fn->getArg(3)});
        rt.builder.CreateRetVoid();
    }

    // internal compact(buffer, stride, hash_offset): move the
    // live dense slots down to [0, live) in insertion order
    // (bitwise memcpy per slot, no clone and no drop), publish
    // used = live and first_live = 0, shrink an oversized cap
    // (cap > 4*live: realloc down to the smallest power of two
    // >= max(4, 2*live), so an append that triggered the
    // compaction still fits and at least live appends follow
    // before the buffer is full again; a failed shrink keeps
    // the old
    // allocation and cap, which stays correct and is retried
    // only after holes again exceed live), then rebuild the
    // index from the stored hashes. Callers prove holes >
    // live (remove, or append at used == cap), so the O(used +
    // cap) work is amortized O(1) per insert/remove. A cap-0
    // container has nothing to compact.
    auto* compactFn = rt.defineInternal(
        "claw.runtime.internal.smq_compact", rt.voidTy,
        {rt.ptrTy, rt.i64Ty, rt.i64Ty});
    {
        auto* buffer = compactFn->getArg(0);
        auto* stride = compactFn->getArg(1);
        auto* hashOffset = compactFn->getArg(2);
        auto* entry =
            llvm::BasicBlock::Create(rt.context, "entry", compactFn);
        auto* moveCond =
            llvm::BasicBlock::Create(rt.context, "move.cond", compactFn);
        auto* moveBody =
            llvm::BasicBlock::Create(rt.context, "move.body", compactFn);
        auto* moveCopy =
            llvm::BasicBlock::Create(rt.context, "move.copy", compactFn);
        auto* moveStore =
            llvm::BasicBlock::Create(rt.context, "move.store", compactFn);
        auto* moveNext =
            llvm::BasicBlock::Create(rt.context, "move.next", compactFn);
        auto* publish =
            llvm::BasicBlock::Create(rt.context, "publish", compactFn);
        auto* shrinkCheck =
            llvm::BasicBlock::Create(rt.context, "shrink.check", compactFn);
        auto* shrinkSize =
            llvm::BasicBlock::Create(rt.context, "shrink.size", compactFn);
        auto* shrinkGrow =
            llvm::BasicBlock::Create(rt.context, "shrink.grow", compactFn);
        auto* shrinkRealloc = llvm::BasicBlock::Create(
            rt.context, "shrink.realloc", compactFn);
        auto* shrinkDone =
            llvm::BasicBlock::Create(rt.context, "shrink.done", compactFn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", compactFn);
        rt.builder.SetInsertPoint(entry);
        auto* cap = loadField(rt, buffer, 2);
        auto* live = loadField(rt, buffer, 1);
        auto* used = loadField(rt, buffer, 3);
        auto* first = loadField(rt, buffer, 4);
        auto* data = loadData(rt, buffer);
        auto* readSlot = rt.builder.CreateAlloca(rt.i64Ty);
        auto* writeSlot = rt.builder.CreateAlloca(rt.i64Ty);
        auto* targetSlot = rt.builder.CreateAlloca(rt.i64Ty);
        rt.builder.CreateStore(first, readSlot);
        rt.builder.CreateStore(i64(rt, 0), writeSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(cap, i64(rt, 0)), moveCond, done);
        rt.builder.SetInsertPoint(moveCond);
        auto* read = rt.builder.CreateLoad(rt.i64Ty, readSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(read, used), moveBody, publish);
        rt.builder.SetInsertPoint(moveBody);
        rt.builder.CreateCondBr(
            slotIsLive(rt, data, read, stride, hashOffset), moveCopy,
            moveNext);
        rt.builder.SetInsertPoint(moveCopy);
        auto* write = rt.builder.CreateLoad(rt.i64Ty, writeSlot);
        rt.builder.CreateStore(
            rt.builder.CreateAdd(write, i64(rt, 1)), writeSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(write, read), moveNext, moveStore);
        rt.builder.SetInsertPoint(moveStore);
        rt.builder.CreateMemCpy(
            slotPtr(rt, data, write, stride), llvm::Align(8),
            slotPtr(rt, data, read, stride), llvm::Align(8), stride);
        rt.builder.CreateBr(moveNext);
        rt.builder.SetInsertPoint(moveNext);
        rt.builder.CreateStore(
            rt.builder.CreateAdd(
                rt.builder.CreateLoad(rt.i64Ty, readSlot), i64(rt, 1)),
            readSlot);
        rt.builder.CreateBr(moveCond);
        rt.builder.SetInsertPoint(publish);
        storeField(rt, buffer, 3, live);
        storeField(rt, buffer, 4, i64(rt, 0));
        rt.builder.CreateBr(shrinkCheck);
        rt.builder.SetInsertPoint(shrinkCheck);
        rt.builder.CreateCondBr(
            rt.builder.CreateAnd(
                rt.builder.CreateICmpSGT(cap, i64(rt, 4)),
                rt.builder.CreateICmpSGT(
                    cap, rt.builder.CreateMul(live, i64(rt, 4)))),
            shrinkSize, shrinkDone);
        rt.builder.SetInsertPoint(shrinkSize);
        rt.builder.CreateStore(i64(rt, 4), targetSlot);
        rt.builder.CreateBr(shrinkGrow);
        rt.builder.SetInsertPoint(shrinkGrow);
        auto* target = rt.builder.CreateLoad(rt.i64Ty, targetSlot);
        auto* want = rt.builder.CreateMul(live, i64(rt, 2));
        auto* growTarget = rt.builder.CreateMul(target, i64(rt, 2));
        rt.builder.CreateStore(
            rt.builder.CreateSelect(
                rt.builder.CreateICmpSLT(target, want), growTarget, target),
            targetSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(target, want), shrinkGrow,
            shrinkRealloc);
        rt.builder.SetInsertPoint(shrinkRealloc);
        auto* nextCap = rt.builder.CreateLoad(rt.i64Ty, targetSlot);
        auto* unit = rt.builder.CreateAdd(stride, i64(rt, 16));
        auto* moved = rt.builder.CreateCall(
            rt.reallocFn,
            {data, rt.builder.CreateMul(nextCap, unit)});
        auto* shrinkOk =
            rt.builder.CreateICmpNE(moved, nullPtr(rt));
        rt.builder.CreateStore(
            rt.builder.CreateSelect(shrinkOk, moved, data),
            fieldPtr(rt, buffer, 0));
        storeField(
            rt, buffer, 2,
            rt.builder.CreateSelect(shrinkOk, nextCap, cap));
        rt.builder.CreateBr(shrinkDone);
        rt.builder.SetInsertPoint(shrinkDone);
        rt.builder.CreateCall(reindexFn, {buffer, stride, hashOffset});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }

    // claw.runtime.smq.commit(buffer): publish one appended
    // dense slot the caller already stored (element/pair plus
    // forced stored hash) at the old used index: live += 1,
    // used += 1, and first_live names the new slot when the
    // container was empty. The index entry is published last
    // by smq.index_insert, so the index never names a slot
    // whose element/hash are not yet stored.
    {
        auto* fn = rt.defineRuntime(
            "claw.runtime.smq.commit", rt.voidTy, {rt.ptrTy});
        rt.builder.SetInsertPoint(
            llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* buffer = fn->getArg(0);
        auto* live = loadField(rt, buffer, 1);
        auto* used = loadField(rt, buffer, 3);
        auto* first = loadField(rt, buffer, 4);
        storeField(rt, buffer, 4,
                   rt.builder.CreateSelect(
                       rt.builder.CreateICmpEQ(live, i64(rt, 0)), used,
                       first));
        storeField(rt, buffer, 1, rt.builder.CreateAdd(live, i64(rt, 1)));
        storeField(rt, buffer, 3, rt.builder.CreateAdd(used, i64(rt, 1)));
        rt.builder.CreateRetVoid();
    }

    // claw.runtime.smq.remove_at(buffer, stride, hash_offset,
    // dense_index, hash): remove one live Set/Map slot leaving
    // a hole (i48). The caller has already moved out or
    // dropped the removed slot's owned parts directly, exactly
    // once, and proves dense_index is a live slot; the forced
    // stored hash is passed in because the slot is about to
    // become a hole. Steps, in order: (1) delete the slot's
    // index entry by backward-shift (Knuth 6.4R) while the
    // dense slots are still intact, so each following cluster
    // entry's home bucket comes from its stored hash; relative
    // cluster order is preserved, so exact-hash candidates
    // keep first-insertion probe order and no tombstone ever
    // exists in the index. (2) Mark the hole (stored hash 0)
    // and live -= 1; no other slot moves, so every other
    // index entry stays valid untouched. (3) If the hole was
    // first_live, advance first_live past the hole prefix
    // (amortized O(1): each slot is passed once between
    // compactions). (4) If holes > live, compact (the
    // proportional threshold, checked here on remove): the
    // triggering remove is O(live), amortized O(1). Every
    // probe is bounded by the table size, so a broken
    // invariant degrades to a stale entry, never an endless
    // loop.
    {
        auto* fn = rt.defineRuntime(
            "claw.runtime.smq.remove_at", rt.voidTy,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty, rt.i64Ty});
        auto* buffer = fn->getArg(0);
        auto* stride = fn->getArg(1);
        auto* hashOffset = fn->getArg(2);
        auto* index = fn->getArg(3);
        auto* hash = fn->getArg(4);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* findCond =
            llvm::BasicBlock::Create(rt.context, "find.cond", fn);
        auto* findBody =
            llvm::BasicBlock::Create(rt.context, "find.body", fn);
        auto* findNext =
            llvm::BasicBlock::Create(rt.context, "find.next", fn);
        auto* findAdvance =
            llvm::BasicBlock::Create(rt.context, "find.advance", fn);
        auto* found = llvm::BasicBlock::Create(rt.context, "found", fn);
        auto* shiftNext =
            llvm::BasicBlock::Create(rt.context, "shift.next", fn);
        auto* shiftCond =
            llvm::BasicBlock::Create(rt.context, "shift.cond", fn);
        auto* shiftBody =
            llvm::BasicBlock::Create(rt.context, "shift.body", fn);
        auto* shiftMove =
            llvm::BasicBlock::Create(rt.context, "shift.move", fn);
        auto* markHole =
            llvm::BasicBlock::Create(rt.context, "mark.hole", fn);
        auto* advanceCond =
            llvm::BasicBlock::Create(rt.context, "advance.cond", fn);
        auto* advanceBody =
            llvm::BasicBlock::Create(rt.context, "advance.body", fn);
        auto* threshold =
            llvm::BasicBlock::Create(rt.context, "threshold", fn);
        auto* compact =
            llvm::BasicBlock::Create(rt.context, "compact", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.SetInsertPoint(entry);
        auto* cap = loadField(rt, buffer, 2);
        auto* live = loadField(rt, buffer, 1);
        auto* used = loadField(rt, buffer, 3);
        auto* first = loadField(rt, buffer, 4);
        auto* data = loadData(rt, buffer);
        auto* base = indexBase(rt, data, cap, stride);
        auto* indexCap = rt.builder.CreateMul(cap, i64(rt, 2));
        auto* mask = rt.builder.CreateSub(indexCap, i64(rt, 1));
        auto* bucketSlot = rt.builder.CreateAlloca(rt.i64Ty);
        auto* holeSlot = rt.builder.CreateAlloca(rt.i64Ty);
        auto* cursorSlot = rt.builder.CreateAlloca(rt.i64Ty);
        auto* probesSlot = rt.builder.CreateAlloca(rt.i64Ty);
        auto* firstSlot = rt.builder.CreateAlloca(rt.i64Ty);
        rt.builder.CreateStore(rt.builder.CreateAnd(hash, mask), bucketSlot);
        rt.builder.CreateStore(i64(rt, 0), probesSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(cap, i64(rt, 0)), findCond, done);
        // (1) Find and backward-shift-delete the index entry.
        rt.builder.SetInsertPoint(findCond);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(
                rt.builder.CreateLoad(rt.i64Ty, probesSlot), indexCap),
            findBody, markHole);
        rt.builder.SetInsertPoint(findBody);
        auto* findBucket = rt.builder.CreateLoad(rt.i64Ty, bucketSlot);
        auto* findEntry = rt.builder.CreateLoad(
            rt.i64Ty,
            rt.builder.CreateInBoundsGEP(rt.i64Ty, base, {findBucket}));
        auto* findLow = rt.builder.CreateAnd(
            findEntry, i64(rt, 0xffffffffLL));
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(
                findLow, rt.builder.CreateAdd(index, i64(rt, 1))),
            found, findNext);
        rt.builder.SetInsertPoint(findNext);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(findEntry, i64(rt, 0)), markHole,
            findAdvance);
        rt.builder.SetInsertPoint(findAdvance);
        rt.builder.CreateStore(
            rt.builder.CreateAnd(
                rt.builder.CreateAdd(findBucket, i64(rt, 1)), mask),
            bucketSlot);
        rt.builder.CreateStore(
            rt.builder.CreateAdd(
                rt.builder.CreateLoad(rt.i64Ty, probesSlot), i64(rt, 1)),
            probesSlot);
        rt.builder.CreateBr(findCond);
        rt.builder.SetInsertPoint(shiftNext);
        auto* shiftCursor = rt.builder.CreateLoad(rt.i64Ty, cursorSlot);
        rt.builder.CreateStore(
            rt.builder.CreateAnd(
                rt.builder.CreateAdd(shiftCursor, i64(rt, 1)), mask),
            cursorSlot);
        rt.builder.CreateBr(shiftCond);
        rt.builder.SetInsertPoint(found);
        rt.builder.CreateStore(findBucket, holeSlot);
        rt.builder.CreateStore(findBucket, cursorSlot);
        rt.builder.CreateStore(
            i64(rt, 0),
            rt.builder.CreateInBoundsGEP(rt.i64Ty, base, {findBucket}));
        rt.builder.CreateBr(shiftNext);
        rt.builder.SetInsertPoint(shiftCond);
        auto* cursor = rt.builder.CreateLoad(rt.i64Ty, cursorSlot);
        auto* cursorEntry = rt.builder.CreateLoad(
            rt.i64Ty,
            rt.builder.CreateInBoundsGEP(rt.i64Ty, base, {cursor}));
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(cursorEntry, i64(rt, 0)), markHole,
            shiftBody);
        rt.builder.SetInsertPoint(shiftBody);
        auto* hole = rt.builder.CreateLoad(rt.i64Ty, holeSlot);
        auto* cursorLow = rt.builder.CreateAnd(
            cursorEntry, i64(rt, 0xffffffffLL));
        auto* cursorSlotPtr = rt.builder.CreateInBoundsGEP(
            rt.i8Ty, data,
            {rt.builder.CreateMul(
                rt.builder.CreateSub(cursorLow, i64(rt, 1)), stride)});
        auto* cursorHash = rt.builder.CreateLoad(
            rt.i64Ty,
            rt.builder.CreateInBoundsGEP(
                rt.i8Ty, cursorSlotPtr, {hashOffset}));
        auto* home = rt.builder.CreateAnd(cursorHash, mask);
        auto* distHome = rt.builder.CreateAnd(
            rt.builder.CreateSub(home, hole), mask);
        auto* distCursor = rt.builder.CreateAnd(
            rt.builder.CreateSub(cursor, hole), mask);
        rt.builder.CreateCondBr(
            rt.builder.CreateOr(
                rt.builder.CreateICmpEQ(distHome, i64(rt, 0)),
                rt.builder.CreateICmpUGT(distHome, distCursor)),
            shiftMove, shiftNext);
        rt.builder.SetInsertPoint(shiftMove);
        rt.builder.CreateStore(
            cursorEntry,
            rt.builder.CreateInBoundsGEP(rt.i64Ty, base, {hole}));
        rt.builder.CreateStore(
            i64(rt, 0),
            rt.builder.CreateInBoundsGEP(rt.i64Ty, base, {cursor}));
        rt.builder.CreateStore(cursor, holeSlot);
        rt.builder.CreateBr(shiftNext);
        // (2) Mark the hole and publish live - 1. The slot's
        // owned bits were already dropped or moved out by the
        // caller; the stale bits left in the hole are never
        // dropped, scanned, or probed (the index entry is
        // gone and the marker is 0).
        rt.builder.SetInsertPoint(markHole);
        rt.builder.CreateStore(
            i64(rt, 0),
            rt.builder.CreateInBoundsGEP(
                rt.i8Ty, slotPtr(rt, data, index, stride), {hashOffset}));
        auto* newLive = rt.builder.CreateSub(live, i64(rt, 1));
        storeField(rt, buffer, 1, newLive);
        rt.builder.CreateStore(first, firstSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(index, first), advanceCond, threshold);
        // (3) Advance first_live past the hole prefix.
        rt.builder.SetInsertPoint(advanceCond);
        auto* firstCursor = rt.builder.CreateLoad(rt.i64Ty, firstSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(firstCursor, used), advanceBody,
            threshold);
        rt.builder.SetInsertPoint(advanceBody);
        auto* firstLive = slotIsLive(
            rt, data, firstCursor, stride, hashOffset);
        rt.builder.CreateStore(
            rt.builder.CreateSelect(
                firstLive, firstCursor,
                rt.builder.CreateAdd(firstCursor, i64(rt, 1))),
            firstSlot);
        rt.builder.CreateCondBr(firstLive, threshold, advanceCond);
        // (4) Proportional compaction threshold: holes > live.
        rt.builder.SetInsertPoint(threshold);
        storeField(
            rt, buffer, 4, rt.builder.CreateLoad(rt.i64Ty, firstSlot));
        auto* holes = rt.builder.CreateSub(used, newLive);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(holes, newLive), compact, done);
        rt.builder.SetInsertPoint(compact);
        rt.builder.CreateCall(compactFn, {buffer, stride, hashOffset});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }

    // claw.runtime.smq.reserve(buffer, stride, align,
    // hash_offset) -> slot: the Set/Map append reserve. The
    // append slot is always the used index (a reinserted key
    // is a new insertion at the end, never a reused hole).
    // While used < cap that slot is returned directly. At
    // used == cap, holes > live compacts in place instead of
    // growing (the same proportional threshold as remove;
    // live < cap/2 afterwards, so the append fits), and
    // otherwise it grows geometrically like vec.reserve (cap
    // 0 -> 4, else cap * 2) and aborts on allocation failure.
    // The allocation is cap*stride dense bytes plus 2*cap i64
    // index entries, and growth rebuilds the index from the
    // stored hashes (holes skipped, dense indices unchanged)
    // before returning the append slot. The caller stores the
    // element/pair and its forced hash, commits
    // (smq.commit), then index_inserts the slot.
    {
        auto* fn = rt.defineRuntime(
            "claw.runtime.smq.reserve", rt.ptrTy,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty});
        auto* buffer = fn->getArg(0);
        auto* stride = fn->getArg(1);
        auto* align = fn->getArg(2);
        auto* hashOffset = fn->getArg(3);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* full = llvm::BasicBlock::Create(rt.context, "full", fn);
        auto* compact = llvm::BasicBlock::Create(rt.context, "compact", fn);
        auto* grow = llvm::BasicBlock::Create(rt.context, "grow", fn);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", fn);
        auto* checked = llvm::BasicBlock::Create(rt.context, "checked", fn);
        auto* grown = llvm::BasicBlock::Create(rt.context, "grown", fn);
        auto* slot = llvm::BasicBlock::Create(rt.context, "slot", fn);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", fn);
        rt.builder.SetInsertPoint(entry);
        auto* live = loadField(rt, buffer, 1);
        auto* cap = loadField(rt, buffer, 2);
        auto* used = loadField(rt, buffer, 3);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(used, cap), slot, full);
        rt.builder.SetInsertPoint(full);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(
                rt.builder.CreateSub(used, live), live),
            compact, grow);
        rt.builder.SetInsertPoint(compact);
        rt.builder.CreateCall(compactFn, {buffer, stride, hashOffset});
        rt.builder.CreateBr(slot);
        rt.builder.SetInsertPoint(grow);
        auto* badShape = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(stride, i64(rt, 1)),
            rt.builder.CreateOr(
                rt.builder.CreateICmpSLT(align, i64(rt, 1)),
                rt.builder.CreateICmpSGT(align, i64(rt, 16))));
        auto* badCap = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(cap, i64(rt, 0)),
            rt.builder.CreateICmpSGT(cap, i64(rt, INT32_MAX / 2)));
        rt.builder.CreateCondBr(
            rt.builder.CreateOr(badShape, badCap), failed, sized);
        rt.builder.SetInsertPoint(sized);
        auto* nextCap = rt.builder.CreateSelect(
            rt.builder.CreateICmpEQ(cap, i64(rt, 0)), i64(rt, 4),
            rt.builder.CreateMul(cap, i64(rt, 2)));
        // Bytes per unit of cap: one dense slot plus two index
        // entries. Refuse a byte count that would overflow.
        auto* unit = rt.builder.CreateAdd(stride, i64(rt, 16));
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(
                nextCap,
                rt.builder.CreateSDiv(i64(rt, INT64_MAX), unit)),
            failed, checked);
        rt.builder.SetInsertPoint(checked);
        auto* bytes = rt.builder.CreateMul(nextCap, unit);
        auto* moved = rt.builder.CreateCall(
            rt.reallocFn, {loadData(rt, buffer), bytes});
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(moved, nullPtr(rt)), failed, grown);
        rt.builder.SetInsertPoint(grown);
        rt.builder.CreateStore(moved, fieldPtr(rt, buffer, 0));
        storeField(rt, buffer, 2, nextCap);
        rt.builder.CreateCall(reindexFn, {buffer, stride, hashOffset});
        rt.builder.CreateBr(slot);
        rt.builder.SetInsertPoint(slot);
        auto* data = loadData(rt, buffer);
        auto* nowUsed = loadField(rt, buffer, 3);
        rt.builder.CreateRet(slotPtr(rt, data, nowUsed, stride));
        rt.builder.SetInsertPoint(failed);
        rt.emitFatal("fatal: collection allocation failed.\n");
    }

    // Capacity family (D5 ratified 2027-01-01), hashed side:
    // reserve(additional) promises room for `additional` more
    // appends without reallocation, try_reserve is the failure
    // channel mirroring try_push, clear keeps the allocation,
    // and shrink_to_fit may reallocate with no exact capacity
    // promised. Capacity itself is not a program surface on
    // Set/Map (ratified: hash-table policy is internal), so
    // these helpers only maintain the representation invariant.
    // Every size is checked before realloc: an absurd request
    // (USize maximum arrives as a negative i64) fails
    // deterministically and immediately, header unchanged.
    //
    // claw.runtime.smq.reserve_capacity(buffer, stride, align,
    // hash_offset, additional) -> i1. Appends land at the used
    // index, so the need is used + additional (holes included:
    // reserving never compacts, and a failed try_reserve
    // leaves the container exactly as it was). Growth keeps
    // cap a power of two, at most 2^31 (dense indices fit the
    // index entry's low 32 bits), and rebuilds the index from
    // the stored hashes like smq.reserve growth.
    {
        auto* fn = rt.defineRuntime(
            "claw.runtime.smq.reserve_capacity", rt.i1Ty,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty, rt.i64Ty});
        auto* buffer = fn->getArg(0);
        auto* stride = fn->getArg(1);
        auto* align = fn->getArg(2);
        auto* hashOffset = fn->getArg(3);
        auto* additional = fn->getArg(4);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", fn);
        auto* targetCond =
            llvm::BasicBlock::Create(rt.context, "target.cond", fn);
        auto* targetBody =
            llvm::BasicBlock::Create(rt.context, "target.body", fn);
        auto* checked = llvm::BasicBlock::Create(rt.context, "checked", fn);
        auto* grown = llvm::BasicBlock::Create(rt.context, "grown", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", fn);
        rt.builder.SetInsertPoint(entry);
        auto* cap = loadField(rt, buffer, 2);
        auto* used = loadField(rt, buffer, 3);
        auto* badShape = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(stride, i64(rt, 1)),
            rt.builder.CreateOr(
                rt.builder.CreateICmpSLT(align, i64(rt, 1)),
                rt.builder.CreateICmpSGT(align, i64(rt, 16))));
        auto* badAdditional = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(additional, i64(rt, 0)),
            rt.builder.CreateICmpSGT(
                additional,
                rt.builder.CreateSub(i64(rt, INT64_MAX), used)));
        rt.builder.CreateCondBr(
            rt.builder.CreateOr(badShape, badAdditional), failed, sized);
        rt.builder.SetInsertPoint(sized);
        auto* need = rt.builder.CreateAdd(used, additional);
        auto* targetSlot = rt.builder.CreateAlloca(rt.i64Ty);
        rt.builder.CreateStore(i64(rt, 4), targetSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLE(need, cap), done, targetCond);
        rt.builder.SetInsertPoint(targetCond);
        auto* target = rt.builder.CreateLoad(rt.i64Ty, targetSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(target, need), targetBody, checked);
        rt.builder.SetInsertPoint(targetBody);
        rt.builder.CreateStore(
            rt.builder.CreateMul(target, i64(rt, 2)), targetSlot);
        rt.builder.CreateBr(targetCond);
        rt.builder.SetInsertPoint(checked);
        auto* nextCap = rt.builder.CreateLoad(rt.i64Ty, targetSlot);
        auto* unit = rt.builder.CreateAdd(stride, i64(rt, 16));
        auto* tooBig = rt.builder.CreateOr(
            rt.builder.CreateICmpSGT(nextCap, i64(rt, INT64_C(1) << 31)),
            rt.builder.CreateICmpSGT(
                nextCap,
                rt.builder.CreateSDiv(i64(rt, INT64_MAX), unit)));
        auto* grow = llvm::BasicBlock::Create(rt.context, "grow", fn);
        rt.builder.CreateCondBr(tooBig, failed, grow);
        rt.builder.SetInsertPoint(grow);
        auto* moved = rt.builder.CreateCall(
            rt.reallocFn,
            {loadData(rt, buffer),
             rt.builder.CreateMul(nextCap, unit)});
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(moved, nullPtr(rt)), failed, grown);
        rt.builder.SetInsertPoint(grown);
        rt.builder.CreateStore(moved, fieldPtr(rt, buffer, 0));
        storeField(rt, buffer, 2, nextCap);
        rt.builder.CreateCall(reindexFn, {buffer, stride, hashOffset});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRet(rt.builder.getTrue());
        rt.builder.SetInsertPoint(failed);
        rt.builder.CreateRet(rt.builder.getFalse());
    }

    // claw.runtime.smq.shrink(buffer, stride, hash_offset):
    // shrink_to_fit. Compaction first (live slots to the
    // front, used = live, holes gone, the compact shrink may
    // already lower cap), then realloc down to the smallest
    // power of two >= max(4, live) -- or the one-byte empty
    // allocation with cap 0 when live is 0 -- and rebuild the
    // index. A failed realloc keeps the old allocation and
    // cap (still correct, index already rebuilt by the
    // compaction): shrink failure is never fatal.
    {
        auto* fn = rt.defineRuntime(
            "claw.runtime.smq.shrink", rt.voidTy,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty});
        auto* buffer = fn->getArg(0);
        auto* stride = fn->getArg(1);
        auto* hashOffset = fn->getArg(2);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* targetCond =
            llvm::BasicBlock::Create(rt.context, "target.cond", fn);
        auto* targetBody =
            llvm::BasicBlock::Create(rt.context, "target.body", fn);
        auto* shrinkCheck =
            llvm::BasicBlock::Create(rt.context, "shrink.check", fn);
        auto* shrink = llvm::BasicBlock::Create(rt.context, "shrink", fn);
        auto* shrunk = llvm::BasicBlock::Create(rt.context, "shrunk", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.SetInsertPoint(entry);
        rt.builder.CreateCall(compactFn, {buffer, stride, hashOffset});
        auto* live = loadField(rt, buffer, 1);
        auto* cap = loadField(rt, buffer, 2);
        auto* targetSlot = rt.builder.CreateAlloca(rt.i64Ty);
        rt.builder.CreateStore(
            rt.builder.CreateSelect(
                rt.builder.CreateICmpEQ(live, i64(rt, 0)), i64(rt, 0),
                i64(rt, 4)),
            targetSlot);
        rt.builder.CreateBr(targetCond);
        rt.builder.SetInsertPoint(targetCond);
        auto* target = rt.builder.CreateLoad(rt.i64Ty, targetSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateAnd(
                rt.builder.CreateICmpSGT(target, i64(rt, 0)),
                rt.builder.CreateICmpSLT(target, live)),
            targetBody, shrinkCheck);
        rt.builder.SetInsertPoint(targetBody);
        rt.builder.CreateStore(
            rt.builder.CreateMul(target, i64(rt, 2)), targetSlot);
        rt.builder.CreateBr(targetCond);
        rt.builder.SetInsertPoint(shrinkCheck);
        auto* nextCap = rt.builder.CreateLoad(rt.i64Ty, targetSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(cap, nextCap), shrink, done);
        rt.builder.SetInsertPoint(shrink);
        auto* unit = rt.builder.CreateAdd(stride, i64(rt, 16));
        auto* bytes = rt.builder.CreateSelect(
            rt.builder.CreateICmpEQ(nextCap, i64(rt, 0)), i64(rt, 1),
            rt.builder.CreateMul(nextCap, unit));
        auto* data = loadData(rt, buffer);
        auto* moved = rt.builder.CreateCall(rt.reallocFn, {data, bytes});
        auto* ok = rt.builder.CreateICmpNE(moved, nullPtr(rt));
        rt.builder.CreateStore(
            rt.builder.CreateSelect(ok, moved, data),
            fieldPtr(rt, buffer, 0));
        storeField(
            rt, buffer, 2,
            rt.builder.CreateSelect(ok, nextCap, cap));
        rt.builder.CreateCondBr(
            rt.builder.CreateAnd(
                ok, rt.builder.CreateICmpSGT(nextCap, i64(rt, 0))),
            shrunk, done);
        rt.builder.SetInsertPoint(shrunk);
        rt.builder.CreateCall(reindexFn, {buffer, stride, hashOffset});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }

    // claw.runtime.smq.clear_header(buffer, stride): publish
    // the empty state for clear -- live = used = first_live =
    // 0 and every index entry zeroed, allocation and cap
    // kept for reuse. Codegen saves the live range first,
    // publishes this empty header, and only then drops the
    // saved elements exactly once, so the container is
    // observably empty while element Drop code runs and no
    // stale index entry can name a cleared slot.
    {
        auto* fn = rt.defineRuntime(
            "claw.runtime.smq.clear_header", rt.voidTy,
            {rt.ptrTy, rt.i64Ty});
        auto* buffer = fn->getArg(0);
        auto* stride = fn->getArg(1);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* zeroCond =
            llvm::BasicBlock::Create(rt.context, "zero.cond", fn);
        auto* zeroBody =
            llvm::BasicBlock::Create(rt.context, "zero.body", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.SetInsertPoint(entry);
        auto* cap = loadField(rt, buffer, 2);
        auto* data = loadData(rt, buffer);
        auto* base = indexBase(rt, data, cap, stride);
        auto* indexCap = rt.builder.CreateMul(cap, i64(rt, 2));
        auto* cursorSlot = rt.builder.CreateAlloca(rt.i64Ty);
        rt.builder.CreateStore(i64(rt, 0), cursorSlot);
        storeField(rt, buffer, 1, i64(rt, 0));
        storeField(rt, buffer, 3, i64(rt, 0));
        storeField(rt, buffer, 4, i64(rt, 0));
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(cap, i64(rt, 0)), zeroCond, done);
        rt.builder.SetInsertPoint(zeroCond);
        auto* cursor = rt.builder.CreateLoad(rt.i64Ty, cursorSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(cursor, indexCap), zeroBody, done);
        rt.builder.SetInsertPoint(zeroBody);
        rt.builder.CreateStore(
            i64(rt, 0),
            rt.builder.CreateInBoundsGEP(rt.i64Ty, base, {cursor}));
        rt.builder.CreateStore(
            rt.builder.CreateAdd(cursor, i64(rt, 1)), cursorSlot);
        rt.builder.CreateBr(zeroCond);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }
}

} // namespace claw::native::runtime::detail
