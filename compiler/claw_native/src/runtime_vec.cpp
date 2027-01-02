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

llvm::Value* fieldPtr(RuntimeIr& rt, llvm::Value* buffer, unsigned index) {
    return rt.builder.CreateStructGEP(rt.bufferTy, buffer, index);
}

} // namespace

// Buffer growth (Vec ratified 2026-12-19, PRD section 2;
// Queue has its own {ptr, len, cap, head} header since i50
// and shares the growth helper below; Set/Map have their
// own hashed header in runtime_smq.cpp since i48). The
// buffer header
// {ptr, len, cap} lives in the owner's slot; reserve/try_reserve
// grow it geometrically (cap 0 -> 4, else cap * 2) and return the
// slot for the next element, commit publishes it (len += 1) after
// codegen stores the element, and pop_slot moves len down and
// returns the vacated slot (null when empty). Element size/alignment
// come from codegen; admitted elements have alignment at most 16,
// which malloc/realloc guarantee, so growth is a plain realloc
// (owned elements move bitwise, drop glue runs only on the live
// len range) and a failed realloc leaves the old buffer untouched
// for try_push.
void addVecDefinitions(RuntimeIr& rt) {
    const auto loadField = [&](llvm::Value* buffer, unsigned index) {
        return rt.builder.CreateLoad(rt.i64Ty, fieldPtr(rt, buffer, index));
    };
    const auto storeField = [&](llvm::Value* buffer, unsigned index, llvm::Value* value) {
        rt.builder.CreateStore(value, fieldPtr(rt, buffer, index));
    };

    // internal grow(buffer, elem_size, elem_align) -> i1: geometric
    // growth; false leaves the header unchanged.
    auto* growFn = rt.defineInternal(
        "claw.runtime.internal.vec_grow", rt.i1Ty, {rt.ptrTy, rt.i64Ty, rt.i64Ty});
    {
        auto* buffer = growFn->getArg(0);
        auto* elemSize = growFn->getArg(1);
        auto* elemAlign = growFn->getArg(2);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", growFn);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", growFn);
        auto* checked = llvm::BasicBlock::Create(rt.context, "checked", growFn);
        auto* grown = llvm::BasicBlock::Create(rt.context, "grown", growFn);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", growFn);
        rt.builder.SetInsertPoint(entry);
        auto* cap = loadField(buffer, 2);
        auto* badShape = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(elemSize, i64(rt, 1)),
            rt.builder.CreateOr(
                rt.builder.CreateICmpSLT(elemAlign, i64(rt, 1)),
                rt.builder.CreateICmpSGT(elemAlign, i64(rt, 16))));
        auto* badCap = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(cap, i64(rt, 0)),
            rt.builder.CreateICmpSGT(cap, i64(rt, INT64_MAX / 2)));
        rt.builder.CreateCondBr(
            rt.builder.CreateOr(badShape, badCap), failed, sized);
        rt.builder.SetInsertPoint(sized);
        auto* nextCap = rt.builder.CreateSelect(
            rt.builder.CreateICmpEQ(cap, i64(rt, 0)), i64(rt, 4),
            rt.builder.CreateMul(cap, i64(rt, 2)));
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(
                nextCap, rt.builder.CreateSDiv(i64(rt, INT64_MAX), elemSize)),
            failed, checked);
        rt.builder.SetInsertPoint(checked);
        auto* bytes = rt.builder.CreateMul(nextCap, elemSize);
        auto* data = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, buffer, 0));
        auto* moved = rt.builder.CreateCall(rt.reallocFn, {data, bytes});
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(moved, nullPtr(rt)), failed, grown);
        rt.builder.SetInsertPoint(grown);
        rt.builder.CreateStore(moved, fieldPtr(rt, buffer, 0));
        storeField(buffer, 2, nextCap);
        rt.builder.CreateRet(rt.builder.getTrue());
        rt.builder.SetInsertPoint(failed);
        rt.builder.CreateRet(rt.builder.getFalse());
    }

    const auto defineReserve = [&](const char* name, bool fallible) {
        auto* fn = rt.defineRuntime(name, rt.ptrTy, {rt.ptrTy, rt.i64Ty, rt.i64Ty});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* grow = llvm::BasicBlock::Create(rt.context, "grow", fn);
        auto* ready = llvm::BasicBlock::Create(rt.context, "ready", fn);
        rt.builder.SetInsertPoint(entry);
        auto* buffer = fn->getArg(0);
        auto* len = loadField(buffer, 1);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(len, loadField(buffer, 2)), ready, grow);
        rt.builder.SetInsertPoint(grow);
        auto* ok = rt.builder.CreateCall(
            growFn, {buffer, fn->getArg(1), fn->getArg(2)});
        rt.builder.CreateCondBr(ok, ready, ready);
        // ready with a failed grow: fallible returns null, the
        // infallible reserve aborts. Distinguish by re-checking cap.
        rt.builder.SetInsertPoint(ready);
        auto* nowLen = loadField(buffer, 1);
        auto* hasRoom = rt.builder.CreateICmpSLT(nowLen, loadField(buffer, 2));
        auto* slotBlock = llvm::BasicBlock::Create(rt.context, "slot", fn);
        auto* failBlock = llvm::BasicBlock::Create(rt.context, "fail", fn);
        rt.builder.CreateCondBr(hasRoom, slotBlock, failBlock);
        rt.builder.SetInsertPoint(slotBlock);
        auto* data = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, buffer, 0));
        auto* offset = rt.builder.CreateMul(nowLen, fn->getArg(1));
        rt.builder.CreateRet(
            rt.builder.CreateInBoundsGEP(rt.i8Ty, data, {offset}));
        rt.builder.SetInsertPoint(failBlock);
        if (fallible) {
            rt.builder.CreateRet(nullPtr(rt));
        } else {
            rt.emitFatal("fatal: collection allocation failed.\n");
        }
    };
    defineReserve("claw.runtime.vec.reserve", false);
    defineReserve("claw.runtime.vec.try_reserve", true);

    { // vec.commit(buffer): len += 1 after the element store.
        auto* fn = rt.defineRuntime("claw.runtime.vec.commit", rt.voidTy, {rt.ptrTy});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* buffer = fn->getArg(0);
        storeField(buffer, 1, rt.builder.CreateAdd(loadField(buffer, 1), i64(rt, 1)));
        rt.builder.CreateRetVoid();
    }
    { // vec.pop_slot(buffer, elem_size) -> slot or null: len moves
      // down first; codegen loads the element out of the slot. The
      // element is moved to the caller, never dropped inside the Vec.
        auto* fn = rt.defineRuntime(
            "claw.runtime.vec.pop_slot", rt.ptrTy, {rt.ptrTy, rt.i64Ty});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* slotBlock = llvm::BasicBlock::Create(rt.context, "slot", fn);
        auto* empty = llvm::BasicBlock::Create(rt.context, "empty", fn);
        rt.builder.SetInsertPoint(entry);
        auto* buffer = fn->getArg(0);
        auto* len = loadField(buffer, 1);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(len, i64(rt, 0)), slotBlock, empty);
        rt.builder.SetInsertPoint(slotBlock);
        auto* nextLen = rt.builder.CreateSub(len, i64(rt, 1));
        storeField(buffer, 1, nextLen);
        auto* data = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, buffer, 0));
        auto* offset = rt.builder.CreateMul(nextLen, fn->getArg(1));
        rt.builder.CreateRet(
            rt.builder.CreateInBoundsGEP(rt.i8Ty, data, {offset}));
        rt.builder.SetInsertPoint(empty);
        rt.builder.CreateRet(nullPtr(rt));
    }

    // Queue (i50 head offset): header {ptr, len, cap, head},
    // live elements [head, head + len), head + len <= cap.
    // pop (builder_smq.cpp) advances head and only compacts
    // when head > len and head >= 64; reserve below appends
    // at head + len, compacting in place when the tail is
    // full and head >= len (moving len elements after head
    // pops, no allocation, so try_push cannot fail there),
    // and otherwise growing geometrically through vec_grow
    // (the {ptr, len, cap} prefix offsets are shared, and
    // doubling cap always passes head + len because the tail
    // was full). Every compaction moves at most as many
    // elements as pops since the last compaction/growth, so
    // push and pop are both amortized O(1); capacity is
    // retained like Vec pop (no shrink), so cap stays
    // O(peak len) and head stays O(len) between compactions.
    const auto queueFieldPtr = [&](llvm::Value* buffer, unsigned index) {
        return rt.builder.CreateStructGEP(rt.queueBufferTy, buffer, index);
    };
    const auto loadQueueField = [&](llvm::Value* buffer, unsigned index) {
        return rt.builder.CreateLoad(rt.i64Ty, queueFieldPtr(buffer, index));
    };
    // internal queue_compact(buffer, elem_size): memmove the
    // live range to the front, head = 0. Elements move
    // bitwise; drop glue runs only on the live range.
    auto* compactFn = rt.defineInternal(
        "claw.runtime.internal.queue_compact", rt.voidTy,
        {rt.ptrTy, rt.i64Ty});
    {
        auto* buffer = compactFn->getArg(0);
        auto* elemSize = compactFn->getArg(1);
        rt.builder.SetInsertPoint(
            llvm::BasicBlock::Create(rt.context, "entry", compactFn));
        auto* data = rt.builder.CreateLoad(rt.ptrTy, queueFieldPtr(buffer, 0));
        auto* len = loadQueueField(buffer, 1);
        auto* head = loadQueueField(buffer, 3);
        auto* source = rt.builder.CreateInBoundsGEP(
            rt.i8Ty, data, {rt.builder.CreateMul(head, elemSize)});
        rt.builder.CreateMemMove(
            data, llvm::Align(1), source, llvm::Align(1),
            rt.builder.CreateMul(len, elemSize));
        rt.builder.CreateStore(i64(rt, 0), queueFieldPtr(buffer, 3));
        rt.builder.CreateRetVoid();
    }
    { // queue.compact(buffer, elem_size): the pop-side
      // threshold compaction entry (builder decides).
        auto* fn = rt.defineRuntime(
            "claw.runtime.queue.compact", rt.voidTy, {rt.ptrTy, rt.i64Ty});
        rt.builder.SetInsertPoint(
            llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(compactFn, {fn->getArg(0), fn->getArg(1)});
        rt.builder.CreateRetVoid();
    }
    const auto defineQueueReserve = [&](const char* name, bool fallible) {
        auto* fn = rt.defineRuntime(name, rt.ptrTy, {rt.ptrTy, rt.i64Ty, rt.i64Ty});
        auto* buffer = fn->getArg(0);
        auto* elemSize = fn->getArg(1);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* full = llvm::BasicBlock::Create(rt.context, "full", fn);
        auto* compact = llvm::BasicBlock::Create(rt.context, "compact", fn);
        auto* grow = llvm::BasicBlock::Create(rt.context, "grow", fn);
        auto* ready = llvm::BasicBlock::Create(rt.context, "ready", fn);
        auto* slotBlock = llvm::BasicBlock::Create(rt.context, "slot", fn);
        auto* failBlock = llvm::BasicBlock::Create(rt.context, "fail", fn);
        rt.builder.SetInsertPoint(entry);
        auto* len = loadQueueField(buffer, 1);
        auto* tail = rt.builder.CreateAdd(len, loadQueueField(buffer, 3));
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(tail, loadQueueField(buffer, 2)),
            slotBlock, full);
        rt.builder.SetInsertPoint(full);
        // Tail full: compact only when head >= len (and
        // head > 0), so the memmove is paid for by the pops
        // that created the head room; a small head grows
        // instead, never memmoving len elements for a slot.
        auto* head = loadQueueField(buffer, 3);
        rt.builder.CreateCondBr(
            rt.builder.CreateAnd(
                rt.builder.CreateICmpSGT(head, i64(rt, 0)),
                rt.builder.CreateICmpSGE(head, len)),
            compact, grow);
        rt.builder.SetInsertPoint(compact);
        rt.builder.CreateCall(compactFn, {buffer, elemSize});
        rt.builder.CreateBr(slotBlock);
        rt.builder.SetInsertPoint(grow);
        auto* ok = rt.builder.CreateCall(
            growFn, {buffer, elemSize, fn->getArg(2)});
        rt.builder.CreateCondBr(ok, ready, ready);
        rt.builder.SetInsertPoint(ready);
        auto* nowTail = rt.builder.CreateAdd(
            loadQueueField(buffer, 1), loadQueueField(buffer, 3));
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(nowTail, loadQueueField(buffer, 2)),
            slotBlock, failBlock);
        rt.builder.SetInsertPoint(slotBlock);
        auto* data = rt.builder.CreateLoad(rt.ptrTy, queueFieldPtr(buffer, 0));
        auto* offset = rt.builder.CreateMul(
            rt.builder.CreateAdd(
                loadQueueField(buffer, 1), loadQueueField(buffer, 3)),
            elemSize);
        rt.builder.CreateRet(
            rt.builder.CreateInBoundsGEP(rt.i8Ty, data, {offset}));
        rt.builder.SetInsertPoint(failBlock);
        if (fallible) {
            rt.builder.CreateRet(nullPtr(rt));
        } else {
            rt.emitFatal("fatal: collection allocation failed.\n");
        }
    };
    defineQueueReserve("claw.runtime.queue.reserve", false);
    defineQueueReserve("claw.runtime.queue.try_reserve", true);

    { // collection.oom(): the infallible-growth abort shared
      // by push/insert and reserve (D5): one fatal diagnostic,
      // no unwinding, no element dropped on the way out.
        auto* fn = rt.defineRuntime(
            "claw.runtime.collection.oom", rt.voidTy, {});
        rt.builder.SetInsertPoint(
            llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.emitFatal("fatal: collection allocation failed.\n");
    }

    // Capacity family (D5 ratified 2027-01-01): reserve(additional)
    // is additive -- room for `additional` more elements without
    // reallocation -- and try_reserve is its failure channel
    // mirroring try_push. The runtime helpers below return i1
    // instead of aborting: codegen turns a false into the
    // collection OOM abort for reserve and into `None` for
    // try_reserve, with the header unchanged either way. Every
    // size computation is checked before realloc, so an absurd
    // request (USize maximum arrives as a negative i64) fails
    // deterministically and immediately, never a hang or a
    // wild allocation. This is the collection contract (push
    // aborts, try_push hands back), not the StringBuilder
    // bounded-hint contract: reserve promises the room, so it
    // may not silently reserve less.
    //
    // internal grow_to(buffer, elem_size, elem_align, need) -> i1:
    // cap >= need afterwards, growing geometrically (0 -> 4,
    // else at least doubling) or straight to need when need is
    // larger. False leaves ptr/cap untouched.
    auto* growToFn = rt.defineInternal(
        "claw.runtime.internal.vec_grow_to", rt.i1Ty,
        {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty});
    {
        auto* buffer = growToFn->getArg(0);
        auto* elemSize = growToFn->getArg(1);
        auto* elemAlign = growToFn->getArg(2);
        auto* need = growToFn->getArg(3);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", growToFn);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", growToFn);
        auto* checked = llvm::BasicBlock::Create(rt.context, "checked", growToFn);
        auto* grown = llvm::BasicBlock::Create(rt.context, "grown", growToFn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", growToFn);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", growToFn);
        rt.builder.SetInsertPoint(entry);
        auto* cap = loadField(buffer, 2);
        auto* badShape = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(elemSize, i64(rt, 1)),
            rt.builder.CreateOr(
                rt.builder.CreateICmpSLT(elemAlign, i64(rt, 1)),
                rt.builder.CreateICmpSGT(elemAlign, i64(rt, 16))));
        auto* badNeed = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(need, i64(rt, 0)),
            rt.builder.CreateICmpSLT(cap, i64(rt, 0)));
        rt.builder.CreateCondBr(
            rt.builder.CreateOr(badShape, badNeed), failed, sized);
        rt.builder.SetInsertPoint(sized);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGE(cap, need), done, checked);
        rt.builder.SetInsertPoint(checked);
        // The largest element count whose byte size fits i64.
        auto* limit = rt.builder.CreateSDiv(i64(rt, INT64_MAX), elemSize);
        auto* doubling = rt.builder.CreateSelect(
            rt.builder.CreateICmpEQ(cap, i64(rt, 0)), i64(rt, 4),
            rt.builder.CreateSelect(
                rt.builder.CreateICmpSGT(
                    cap, rt.builder.CreateSDiv(limit, i64(rt, 2))),
                need, rt.builder.CreateMul(cap, i64(rt, 2))));
        auto* nextCap = rt.builder.CreateSelect(
            rt.builder.CreateICmpSGT(need, doubling), need, doubling);
        auto* cappedCap = rt.builder.CreateSelect(
            rt.builder.CreateICmpSGT(nextCap, limit), need, nextCap);
        auto* growBlock =
            llvm::BasicBlock::Create(rt.context, "grow", growToFn);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(need, limit), failed, growBlock);
        rt.builder.SetInsertPoint(growBlock);
        auto* bytes = rt.builder.CreateMul(cappedCap, elemSize);
        auto* data = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, buffer, 0));
        auto* moved = rt.builder.CreateCall(rt.reallocFn, {data, bytes});
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(moved, nullPtr(rt)), failed, grown);
        rt.builder.SetInsertPoint(grown);
        rt.builder.CreateStore(moved, fieldPtr(rt, buffer, 0));
        storeField(buffer, 2, cappedCap);
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRet(rt.builder.getTrue());
        rt.builder.SetInsertPoint(failed);
        rt.builder.CreateRet(rt.builder.getFalse());
    }

    // internal shrink_to_len(buffer, elem_size): realloc the
    // {ptr, len, cap} prefix down to len (one freeable byte and
    // cap 0 when empty, the empty-container shape). A failed
    // shrink keeps the old allocation and cap: shrink_to_fit
    // may reallocate and promises no exact capacity, so failure
    // is never fatal and the container stays valid.
    auto* shrinkFn = rt.defineInternal(
        "claw.runtime.internal.vec_shrink", rt.voidTy,
        {rt.ptrTy, rt.i64Ty});
    {
        auto* buffer = shrinkFn->getArg(0);
        auto* elemSize = shrinkFn->getArg(1);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", shrinkFn);
        auto* shrink = llvm::BasicBlock::Create(rt.context, "shrink", shrinkFn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", shrinkFn);
        rt.builder.SetInsertPoint(entry);
        auto* len = loadField(buffer, 1);
        auto* cap = loadField(buffer, 2);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(cap, len), shrink, done);
        rt.builder.SetInsertPoint(shrink);
        auto* bytes = rt.builder.CreateSelect(
            rt.builder.CreateICmpEQ(len, i64(rt, 0)), i64(rt, 1),
            rt.builder.CreateMul(len, elemSize));
        auto* data = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, buffer, 0));
        auto* moved = rt.builder.CreateCall(rt.reallocFn, {data, bytes});
        auto* ok = rt.builder.CreateICmpNE(moved, nullPtr(rt));
        rt.builder.CreateStore(
            rt.builder.CreateSelect(ok, moved, data),
            fieldPtr(rt, buffer, 0));
        storeField(
            buffer, 2, rt.builder.CreateSelect(ok, len, cap));
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }

    { // vec.reserve_capacity(buffer, elem_size, elem_align,
      // additional) -> i1: cap >= len + additional afterwards.
        auto* fn = rt.defineRuntime(
            "claw.runtime.vec.reserve_capacity", rt.i1Ty,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty});
        auto* buffer = fn->getArg(0);
        auto* additional = fn->getArg(3);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* grow = llvm::BasicBlock::Create(rt.context, "grow", fn);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", fn);
        rt.builder.SetInsertPoint(entry);
        auto* len = loadField(buffer, 1);
        auto* bad = rt.builder.CreateOr(
            rt.builder.CreateICmpSLT(additional, i64(rt, 0)),
            rt.builder.CreateICmpSGT(
                additional,
                rt.builder.CreateSub(i64(rt, INT64_MAX), len)));
        rt.builder.CreateCondBr(bad, failed, grow);
        rt.builder.SetInsertPoint(grow);
        auto* ok = rt.builder.CreateCall(
            growToFn,
            {buffer, fn->getArg(1), fn->getArg(2),
             rt.builder.CreateAdd(len, additional)});
        rt.builder.CreateRet(ok);
        rt.builder.SetInsertPoint(failed);
        rt.builder.CreateRet(rt.builder.getFalse());
    }
    { // vec.shrink(buffer, elem_size): shrink_to_fit.
        auto* fn = rt.defineRuntime(
            "claw.runtime.vec.shrink", rt.voidTy, {rt.ptrTy, rt.i64Ty});
        rt.builder.SetInsertPoint(
            llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(shrinkFn, {fn->getArg(0), fn->getArg(1)});
        rt.builder.CreateRetVoid();
    }
    { // queue.reserve_capacity(buffer, elem_size, elem_align,
      // additional) -> i1: room for `additional` more pushes
      // without reallocation. Tail room counts as-is; when the
      // head room covers the request the live range compacts
      // (no allocation, cannot fail); otherwise grow_to
      // head + len + additional with head preserved. False (absurd
      // request or realloc failure) leaves the header and the
      // live range untouched: compaction only happens on the
      // path that needs no allocation.
        auto* fn = rt.defineRuntime(
            "claw.runtime.queue.reserve_capacity", rt.i1Ty,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty});
        auto* buffer = fn->getArg(0);
        auto* additional = fn->getArg(3);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* checkCompact =
            llvm::BasicBlock::Create(rt.context, "check.compact", fn);
        auto* compact = llvm::BasicBlock::Create(rt.context, "compact", fn);
        auto* grow = llvm::BasicBlock::Create(rt.context, "grow", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", fn);
        rt.builder.SetInsertPoint(entry);
        auto* len = loadQueueField(buffer, 1);
        auto* cap = loadQueueField(buffer, 2);
        auto* head = loadQueueField(buffer, 3);
        auto* tailRoom = rt.builder.CreateSub(
            cap, rt.builder.CreateAdd(head, len));
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLT(additional, i64(rt, 0)), failed,
            checkCompact);
        rt.builder.SetInsertPoint(checkCompact);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSLE(additional, tailRoom), done, compact);
        rt.builder.SetInsertPoint(compact);
        // Head room covers it: len + additional <= cap, so
        // compacting to the front makes the room without
        // allocating. The comparison is additional <= cap - len,
        // computed without overflow (cap >= len by invariant).
        auto* compactCovers = rt.builder.CreateICmpSLE(
            additional, rt.builder.CreateSub(cap, len));
        auto* compactBlock =
            llvm::BasicBlock::Create(rt.context, "compact.move", fn);
        rt.builder.CreateCondBr(compactCovers, compactBlock, grow);
        rt.builder.SetInsertPoint(compactBlock);
        rt.builder.CreateCall(compactFn, {buffer, fn->getArg(1)});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(grow);
        // Growth keeps head, so the need is head + len +
        // additional (the tail the pushes will reach), checked
        // without overflow; compacting first would also work
        // but a failed grow would then leave the queue moved,
        // and try_reserve promises the queue unchanged.
        auto* tail = rt.builder.CreateAdd(head, len);
        auto* bad = rt.builder.CreateICmpSGT(
            additional, rt.builder.CreateSub(i64(rt, INT64_MAX), tail));
        auto* growBlock =
            llvm::BasicBlock::Create(rt.context, "grow.call", fn);
        rt.builder.CreateCondBr(bad, failed, growBlock);
        rt.builder.SetInsertPoint(growBlock);
        auto* ok = rt.builder.CreateCall(
            growToFn,
            {buffer, fn->getArg(1), fn->getArg(2),
             rt.builder.CreateAdd(tail, additional)});
        rt.builder.CreateRet(ok);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRet(rt.builder.getTrue());
        rt.builder.SetInsertPoint(failed);
        rt.builder.CreateRet(rt.builder.getFalse());
    }
    { // queue.shrink(buffer, elem_size): compact the live
      // range to the front (head = 0), then shrink cap to len.
        auto* fn = rt.defineRuntime(
            "claw.runtime.queue.shrink", rt.voidTy, {rt.ptrTy, rt.i64Ty});
        rt.builder.SetInsertPoint(
            llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(compactFn, {fn->getArg(0), fn->getArg(1)});
        rt.builder.CreateCall(shrinkFn, {fn->getArg(0), fn->getArg(1)});
        rt.builder.CreateRetVoid();
    }
}

} // namespace claw::native::runtime::detail
