#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>

#include <cstdint>
#include <vector>

namespace claw::native::runtime::detail {
namespace {

llvm::Constant* i64(RuntimeIr& rt, std::int64_t value) {
    return llvm::ConstantInt::get(rt.i64Ty, static_cast<std::uint64_t>(value));
}

llvm::Value* nullPtr(RuntimeIr& rt) {
    return llvm::ConstantPointerNull::get(rt.ptrTy);
}

// malloc(request) or fatal(message); insert point ends in the ok block.
llvm::Value* mallocOrFatal(RuntimeIr& rt, llvm::Function* fn,
                           llvm::Value* request, const char* message) {
    auto* ptr = rt.builder.CreateCall(rt.mallocFn, {request});
    auto* failed = llvm::BasicBlock::Create(rt.context, "alloc.failed", fn);
    auto* ok = llvm::BasicBlock::Create(rt.context, "alloc.ok", fn);
    rt.builder.CreateCondBr(rt.builder.CreateICmpEQ(ptr, nullPtr(rt)), failed, ok);
    rt.builder.SetInsertPoint(failed);
    rt.emitFatal(message);
    rt.builder.SetInsertPoint(ok);
    return ptr;
}

// One combined invalid-id message for arena.check's stale
// (debug) and bounds (every mode) paths; see the arena.check
// comment for why neither mode may claim the other's cause. A
// single constant so the two paths cannot drift apart again.
constexpr const char* kArenaInvalidIdPanic =
    "panic: arena id is invalid for this arena: it is stale "
    "(issued before the last `reset()`), belongs to a "
    "different arena, or is out of bounds; use `try_get` or "
    "`try_get_mut` to handle an invalid id\n";

llvm::Value* fieldPtr(RuntimeIr& rt, llvm::Value* arena, unsigned index) {
    return rt.builder.CreateStructGEP(rt.arenaTy, arena, index);
}

} // namespace

void addMemoryDefinitions(RuntimeIr& rt) {
    { // defect.division_by_zero: message, fflush(stderr), abort.
        auto* fn = rt.defineRuntime("claw.runtime.defect.division_by_zero", rt.voidTy, {});
        fn->addFnAttr(llvm::Attribute::NoReturn);
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(
            rt.fputsFn,
            {rt.cstr("fatal: integer division or remainder by zero; the divisor must be nonzero.\n"),
             rt.loadStderr()});
        rt.builder.CreateCall(rt.fflushFn, {rt.loadStderr()});
        rt.builder.CreateCall(rt.abortFn, {});
        rt.builder.CreateUnreachable();
    }
    { // defect.shift_out_of_range: message, fflush(stderr), abort.
        auto* fn = rt.defineRuntime("claw.runtime.defect.shift_out_of_range", rt.voidTy, {});
        fn->addFnAttr(llvm::Attribute::NoReturn);
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(
            rt.fputsFn,
            {rt.cstr("fatal: shift count is negative or at least the integer width; the shift count must be smaller than the width.\n"),
             rt.loadStderr()});
        rt.builder.CreateCall(rt.fflushFn, {rt.loadStderr()});
        rt.builder.CreateCall(rt.abortFn, {});
        rt.builder.CreateUnreachable();
    }
    { // defect.integer_overflow: message, fflush(stderr), abort.
        auto* fn = rt.defineRuntime("claw.runtime.defect.integer_overflow", rt.voidTy, {});
        fn->addFnAttr(llvm::Attribute::NoReturn);
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(
            rt.fputsFn,
            {rt.cstr("fatal: integer overflow; the result does not fit the integer type. Use checked_*, wrapping_* or saturating_* to choose another behaviour.\n"),
             rt.loadStderr()});
        rt.builder.CreateCall(rt.fflushFn, {rt.loadStderr()});
        rt.builder.CreateCall(rt.abortFn, {});
        rt.builder.CreateUnreachable();
    }
    // Bounds defects carry the offending values: fprintf with the
    // index/range and length, fflush(stderr), abort. Same fatal
    // style as the overflow/division/shift defects above; the
    // success path pays only the bounds compare it already had,
    // because the values are already materialized for that compare.
    const auto defineBoundsDefect = [&rt](const char* symbol,
                                          unsigned i64Params,
                                          const char* format) {
        std::vector<llvm::Type*> params(i64Params, rt.i64Ty);
        auto* fn = rt.defineRuntime(symbol, rt.voidTy, params);
        fn->addFnAttr(llvm::Attribute::NoReturn);
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        std::vector<llvm::Value*> args{rt.loadStderr(), rt.cstr(format)};
        for (unsigned i = 0; i < i64Params; ++i) {
            args.push_back(fn->getArg(i));
        }
        rt.builder.CreateCall(rt.fprintfFn, args);
        rt.builder.CreateCall(rt.fflushFn, {rt.loadStderr()});
        rt.builder.CreateCall(rt.abortFn, {});
        rt.builder.CreateUnreachable();
    };
    // defect.index_out_of_bounds(index, length): Array/Vec/Span
    // indexing and replace(i, v) in every mode.
    defineBoundsDefect(
        "claw.runtime.defect.index_out_of_bounds", 2,
        "fatal: index out of bounds: index %llu is not within length %llu; "
        "the index must be smaller than the length.\n");
    // defect.span_out_of_bounds(start, end, length): span(a, b).
    defineBoundsDefect(
        "claw.runtime.defect.span_out_of_bounds", 3,
        "fatal: span range out of bounds: span(%llu, %llu) is not within "
        "length %llu; keep start <= end <= length, or use try_span(...) "
        "for a checked span.\n");
    // defect.str_range_out_of_bounds(start, end, length): text
    // byte-range view text[a..b]; end is the exclusive end, so an
    // inclusive a..=b reports b + 1 (saturated at USize maximum).
    // Also fires for a reversed range and for ends off a UTF-8 boundary.
    defineBoundsDefect(
        "claw.runtime.defect.str_range_out_of_bounds", 3,
        "fatal: string range out of bounds: range %llu..%llu is not within "
        "length %llu or not on a UTF-8 boundary; keep both ends on UTF-8 "
        "boundaries within the length, or use get(range) for a checked "
        "Maybe[Str] view.\n");
    // defect.bounds: generic fallback for a bounds defect block
    // whose index/length values were not stashed (still named).
    defineBoundsDefect(
        "claw.runtime.defect.bounds", 0,
        "fatal: index out of bounds; the access is not within the length.\n");
    // defect.unreachable_choice: pick switch reached no case; an
    // internal invariant, named instead of a silent trap.
    defineBoundsDefect(
        "claw.runtime.defect.unreachable_choice", 0,
        "fatal: internal defect: pick reached no matching case.\n");
    { // anchor.alloc(size): at least one byte, fatal on failure.
        auto* fn = rt.defineRuntime("claw.runtime.anchor.alloc", rt.ptrTy, {rt.i64Ty});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* size = fn->getArg(0);
        auto* request = rt.builder.CreateSelect(
            rt.builder.CreateICmpSLE(size, i64(rt, 0)), i64(rt, 1), size);
        auto* ptr = mallocOrFatal(rt, fn, request, "fatal: Anchor allocation failed.\n");
        rt.builder.CreateRet(ptr);
    }
    { // anchor.free(ptr)
        auto* fn = rt.defineRuntime("claw.runtime.anchor.free", rt.voidTy, {rt.ptrTy});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(rt.freeFn, {fn->getArg(0)});
        rt.builder.CreateRetVoid();
    }
    { // closure.alloc(size): move-capture environment, fatal on failure.
        auto* fn = rt.defineRuntime("claw.runtime.closure.alloc", rt.ptrTy, {rt.i64Ty});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* size = fn->getArg(0);
        auto* request = rt.builder.CreateSelect(
            rt.builder.CreateICmpSLE(size, i64(rt, 0)), i64(rt, 1), size);
        auto* ptr = mallocOrFatal(
            rt, fn, request, "fatal: closure environment allocation failed.\n");
        rt.builder.CreateRet(ptr);
    }
    { // closure.free(ptr)
        auto* fn = rt.defineRuntime("claw.runtime.closure.free", rt.voidTy, {rt.ptrTy});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(rt.freeFn, {fn->getArg(0)});
        rt.builder.CreateRetVoid();
    }
    { // string.alloc(capacity): negative is fatal, zero allocates one byte.
        auto* fn = rt.defineRuntime("claw.runtime.string.alloc", rt.ptrTy, {rt.i64Ty});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* invalid = llvm::BasicBlock::Create(rt.context, "invalid", fn);
        auto* valid = llvm::BasicBlock::Create(rt.context, "valid", fn);
        rt.builder.SetInsertPoint(entry);
        auto* capacity = fn->getArg(0);
        rt.builder.CreateCondBr(rt.builder.CreateICmpSLT(capacity, i64(rt, 0)), invalid, valid);
        rt.builder.SetInsertPoint(invalid);
        rt.emitFatal("fatal: String capacity is outside the platform allocation range.\n");
        rt.builder.SetInsertPoint(valid);
        auto* request = rt.builder.CreateSelect(
            rt.builder.CreateICmpEQ(capacity, i64(rt, 0)), i64(rt, 1), capacity);
        auto* ptr = mallocOrFatal(rt, fn, request, "fatal: String allocation failed.\n");
        rt.builder.CreateRet(ptr);
    }
    { // string.copy(dst, src, length): checked memcpy for length > 0.
        auto* fn = rt.defineRuntime("claw.runtime.string.copy", rt.voidTy,
                                    {rt.ptrTy, rt.ptrTy, rt.i64Ty});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* check = llvm::BasicBlock::Create(rt.context, "check", fn);
        auto* invalid = llvm::BasicBlock::Create(rt.context, "invalid", fn);
        auto* copy = llvm::BasicBlock::Create(rt.context, "copy", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.SetInsertPoint(entry);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(fn->getArg(2), i64(rt, 0)), check, done);
        rt.builder.SetInsertPoint(check);
        auto* bad = rt.builder.CreateOr(
            rt.builder.CreateICmpEQ(fn->getArg(0), nullPtr(rt)),
            rt.builder.CreateICmpEQ(fn->getArg(1), nullPtr(rt)));
        rt.builder.CreateCondBr(bad, invalid, copy);
        rt.builder.SetInsertPoint(invalid);
        rt.emitFatal("fatal: invalid String copy range.\n");
        rt.builder.SetInsertPoint(copy);
        rt.builder.CreateCall(rt.memcpyFn, {fn->getArg(0), fn->getArg(1), fn->getArg(2)});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }
    { // string.free(ptr)
        auto* fn = rt.defineRuntime("claw.runtime.string.free", rt.voidTy, {rt.ptrTy});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateCall(rt.freeFn, {fn->getArg(0)});
        rt.builder.CreateRetVoid();
    }

    // Arena (final Arena[T] / Id[T], spec/memory_model/arena.md):
    // header {blocks, len, cap, generation, tag, stride, alignment,
    // block_slots}. Payloads live in fixed-size slots inside heap
    // blocks that never move, so payload addresses are stable; only
    // the block directory reallocs. Tag is unique per arena for the
    // life of the process; generation starts at 1 and rises on reset.
    // Typed payload drop is codegen glue (reverse order) before
    // reset/free here move counters and release storage.
    auto* arenaNextTag = new llvm::GlobalVariable(
        rt.module, rt.i64Ty, false, llvm::GlobalValue::InternalLinkage,
        i64(rt, 1), "claw.runtime.internal.arena_next_tag");
    const auto loadField = [&](llvm::Value* arena, unsigned index) {
        return rt.builder.CreateLoad(rt.i64Ty, fieldPtr(rt, arena, index));
    };
    const auto storeField = [&](llvm::Value* arena, unsigned index, llvm::Value* value) {
        rt.builder.CreateStore(value, fieldPtr(rt, arena, index));
    };

    // internal slot(arena, index): blocks[index / block_slots] +
    // (index % block_slots) * stride. Unchecked; callers validate.
    auto* slotFn = rt.defineInternal(
        "claw.runtime.internal.arena_slot", rt.ptrTy, {rt.ptrTy, rt.i64Ty});
    {
        auto* arena = slotFn->getArg(0);
        auto* index = slotFn->getArg(1);
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", slotFn));
        auto* blocks = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, arena, 0));
        auto* blockSlots = loadField(arena, 7);
        auto* stride = loadField(arena, 5);
        auto* blockIndex = rt.builder.CreateSDiv(index, blockSlots);
        auto* blockPtr = rt.builder.CreateInBoundsGEP(rt.ptrTy, blocks, {blockIndex});
        auto* block = rt.builder.CreateLoad(rt.ptrTy, blockPtr);
        auto* offset = rt.builder.CreateMul(
            rt.builder.CreateSRem(index, blockSlots), stride);
        rt.builder.CreateRet(rt.builder.CreateInBoundsGEP(rt.i8Ty, block, {offset}));
    }

    // internal allocate_block(arena) -> ptr or null: over-allocate by
    // the alignment, align the slot base up, stash the raw malloc
    // pointer in the word just before it for free.
    auto* allocateBlock = rt.defineInternal(
        "claw.runtime.internal.arena_allocate_block", rt.ptrTy, {rt.ptrTy});
    {
        auto* arena = allocateBlock->getArg(0);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", allocateBlock);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", allocateBlock);
        auto* alloc = llvm::BasicBlock::Create(rt.context, "alloc", allocateBlock);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", allocateBlock);
        auto* ok = llvm::BasicBlock::Create(rt.context, "ok", allocateBlock);
        rt.builder.SetInsertPoint(entry);
        auto* stride = loadField(arena, 5);
        auto* alignment = loadField(arena, 6);
        auto* blockSlots = loadField(arena, 7);
        auto* tooMany = rt.builder.CreateICmpSGT(
            blockSlots, rt.builder.CreateSDiv(i64(rt, INT64_MAX), stride));
        rt.builder.CreateCondBr(tooMany, failed, sized);
        rt.builder.SetInsertPoint(sized);
        auto* bytes = rt.builder.CreateMul(blockSlots, stride);
        auto* limit = rt.builder.CreateSub(
            rt.builder.CreateSub(i64(rt, INT64_MAX), alignment), i64(rt, 8));
        rt.builder.CreateCondBr(rt.builder.CreateICmpSGT(bytes, limit), failed, alloc);
        rt.builder.SetInsertPoint(alloc);
        auto* request = rt.builder.CreateAdd(
            rt.builder.CreateAdd(bytes, alignment), i64(rt, 8));
        auto* raw = rt.builder.CreateCall(rt.mallocFn, {request});
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(raw, nullPtr(rt)), failed, ok);
        rt.builder.SetInsertPoint(failed);
        rt.builder.CreateRet(nullPtr(rt));
        rt.builder.SetInsertPoint(ok);
        auto* addr = rt.builder.CreateAdd(
            rt.builder.CreatePtrToInt(raw, rt.i64Ty), i64(rt, 8));
        auto* mask = rt.builder.CreateNot(rt.builder.CreateSub(alignment, i64(rt, 1)));
        auto* aligned = rt.builder.CreateAnd(
            rt.builder.CreateAdd(addr, rt.builder.CreateSub(alignment, i64(rt, 1))), mask);
        auto* base = rt.builder.CreateIntToPtr(aligned, rt.ptrTy);
        auto* stash = rt.builder.CreateInBoundsGEP(rt.i8Ty, base, {i64(rt, -8)});
        rt.builder.CreateStore(raw, stash);
        rt.builder.CreateRet(base);
    }

    // internal grow(arena) -> i1: one more block; false leaves the
    // arena unchanged (try_alloc reports None).
    auto* growFn = rt.defineInternal(
        "claw.runtime.internal.arena_grow", rt.i1Ty, {rt.ptrTy});
    {
        auto* arena = growFn->getArg(0);
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", growFn);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", growFn);
        auto* directoryOk = llvm::BasicBlock::Create(rt.context, "directory.ok", growFn);
        auto* blockOk = llvm::BasicBlock::Create(rt.context, "block.ok", growFn);
        auto* failed = llvm::BasicBlock::Create(rt.context, "failed", growFn);
        rt.builder.SetInsertPoint(entry);
        auto* cap = loadField(arena, 2);
        auto* blockSlots = loadField(arena, 7);
        auto* blocksNow = rt.builder.CreateSDiv(cap, blockSlots);
        auto* nextBlocks = rt.builder.CreateAdd(blocksNow, i64(rt, 1));
        auto* tooMany = rt.builder.CreateICmpSGT(
            nextBlocks, rt.builder.CreateSDiv(i64(rt, INT64_MAX), i64(rt, 8)));
        rt.builder.CreateCondBr(tooMany, failed, sized);
        rt.builder.SetInsertPoint(sized);
        auto* blocks = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, arena, 0));
        auto* directory = rt.builder.CreateCall(
            rt.reallocFn, {blocks, rt.builder.CreateMul(nextBlocks, i64(rt, 8))});
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(directory, nullPtr(rt)), failed, directoryOk);
        rt.builder.SetInsertPoint(directoryOk);
        rt.builder.CreateStore(directory, fieldPtr(rt, arena, 0));
        auto* block = rt.builder.CreateCall(allocateBlock, {arena});
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(block, nullPtr(rt)), failed, blockOk);
        rt.builder.SetInsertPoint(blockOk);
        auto* entryPtr = rt.builder.CreateInBoundsGEP(rt.ptrTy, directory, {blocksNow});
        rt.builder.CreateStore(block, entryPtr);
        storeField(arena, 2, rt.builder.CreateAdd(cap, blockSlots));
        rt.builder.CreateRet(rt.builder.getTrue());
        rt.builder.SetInsertPoint(failed);
        rt.builder.CreateRet(rt.builder.getFalse());
    }

    { // arena.new(elem_size, elem_align): OOM aborts.
        auto* fn = rt.defineRuntime(
            "claw.runtime.arena.new", rt.ptrTy, {rt.i64Ty, rt.i64Ty});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* overflow = llvm::BasicBlock::Create(rt.context, "overflow", fn);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", fn);
        rt.builder.SetInsertPoint(entry);
        auto* size = rt.builder.CreateSelect(
            rt.builder.CreateICmpSLT(fn->getArg(0), i64(rt, 1)), i64(rt, 1), fn->getArg(0));
        auto* alignment = rt.builder.CreateSelect(
            rt.builder.CreateICmpSLT(fn->getArg(1), i64(rt, 1)), i64(rt, 1), fn->getArg(1));
        auto* limit = rt.builder.CreateSub(
            i64(rt, INT64_MAX), rt.builder.CreateSub(alignment, i64(rt, 1)));
        rt.builder.CreateCondBr(rt.builder.CreateICmpSGT(size, limit), overflow, sized);
        rt.builder.SetInsertPoint(overflow);
        rt.emitFatal("fatal: Arena memory allocation failed.\n");
        rt.builder.SetInsertPoint(sized);
        auto* mask = rt.builder.CreateNot(rt.builder.CreateSub(alignment, i64(rt, 1)));
        auto* stride = rt.builder.CreateAnd(
            rt.builder.CreateAdd(size, rt.builder.CreateSub(alignment, i64(rt, 1))), mask);
        auto* arena = mallocOrFatal(rt, fn, i64(rt, 64),
                                    "fatal: Arena memory allocation failed.\n");
        auto* tag = rt.builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Add, arenaNextTag, i64(rt, 1),
            llvm::MaybeAlign(8), llvm::AtomicOrdering::SequentiallyConsistent);
        auto* blockSlots = rt.builder.CreateSelect(
            rt.builder.CreateICmpSGE(stride, i64(rt, 65536)), i64(rt, 1),
            rt.builder.CreateSDiv(i64(rt, 65536), stride));
        rt.builder.CreateStore(nullPtr(rt), fieldPtr(rt, arena, 0));
        storeField(arena, 1, i64(rt, 0));
        storeField(arena, 2, i64(rt, 0));
        storeField(arena, 3, i64(rt, 1));
        storeField(arena, 4, tag);
        storeField(arena, 5, stride);
        storeField(arena, 6, alignment);
        storeField(arena, 7, blockSlots);
        rt.builder.CreateRet(arena);
    }
    { // arena.free(ptr): payloads already dropped by codegen glue.
        auto* fn = rt.defineRuntime("claw.runtime.arena.free", rt.voidTy, {rt.ptrTy});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* loop = llvm::BasicBlock::Create(rt.context, "loop", fn);
        auto* body = llvm::BasicBlock::Create(rt.context, "body", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.SetInsertPoint(entry);
        auto* arena = fn->getArg(0);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(arena, nullPtr(rt)), done, loop);
        // done is also the loop exit; the null path skips the frees
        // below by branching over them through a separate block.
        auto* release = llvm::BasicBlock::Create(rt.context, "release", fn);
        rt.builder.SetInsertPoint(loop);
        auto* indexSlot = rt.builder.CreateAlloca(rt.i64Ty, nullptr, "index");
        rt.builder.CreateStore(i64(rt, 0), indexSlot);
        auto* check = llvm::BasicBlock::Create(rt.context, "check", fn);
        rt.builder.CreateBr(check);
        rt.builder.SetInsertPoint(check);
        auto* index = rt.builder.CreateLoad(rt.i64Ty, indexSlot);
        auto* blocksNow = rt.builder.CreateSDiv(loadField(arena, 2), loadField(arena, 7));
        rt.builder.CreateCondBr(rt.builder.CreateICmpSLT(index, blocksNow), body, release);
        rt.builder.SetInsertPoint(body);
        auto* blocks = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, arena, 0));
        auto* block = rt.builder.CreateLoad(
            rt.ptrTy, rt.builder.CreateInBoundsGEP(rt.ptrTy, blocks, {index}));
        auto* raw = rt.builder.CreateLoad(
            rt.ptrTy, rt.builder.CreateInBoundsGEP(rt.i8Ty, block, {i64(rt, -8)}));
        rt.builder.CreateCall(rt.freeFn, {raw});
        rt.builder.CreateStore(rt.builder.CreateAdd(index, i64(rt, 1)), indexSlot);
        rt.builder.CreateBr(check);
        rt.builder.SetInsertPoint(release);
        auto* directory = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, arena, 0));
        rt.builder.CreateCall(rt.freeFn, {directory});
        rt.builder.CreateCall(rt.freeFn, {arena});
        rt.builder.CreateBr(done);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }
    const auto defineFieldReader = [&](const char* name, unsigned index) {
        auto* fn = rt.defineRuntime(name, rt.i64Ty, {rt.ptrTy});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateRet(loadField(fn->getArg(0), index));
    };
    defineFieldReader("claw.runtime.arena.len", 1);
    defineFieldReader("claw.runtime.arena.generation", 3);
    defineFieldReader("claw.runtime.arena.tag", 4);
    const auto defineReserve = [&](const char* name, bool fallible) {
        auto* fn = rt.defineRuntime(name, rt.ptrTy, {rt.ptrTy});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* grow = llvm::BasicBlock::Create(rt.context, "grow", fn);
        auto* grown = llvm::BasicBlock::Create(rt.context, "grown", fn);
        auto* ready = llvm::BasicBlock::Create(rt.context, "ready", fn);
        rt.builder.SetInsertPoint(entry);
        auto* arena = fn->getArg(0);
        auto* len = loadField(arena, 1);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpEQ(len, loadField(arena, 2)), grow, ready);
        rt.builder.SetInsertPoint(grow);
        auto* ok = rt.builder.CreateCall(growFn, {arena});
        rt.builder.CreateCondBr(ok, grown, ready);
        // ready with a failed grow: fallible returns null, the
        // infallible reserve aborts. Distinguish by re-checking cap.
        rt.builder.SetInsertPoint(grown);
        rt.builder.CreateBr(ready);
        rt.builder.SetInsertPoint(ready);
        auto* nowLen = loadField(arena, 1);
        auto* hasRoom = rt.builder.CreateICmpSLT(nowLen, loadField(arena, 2));
        auto* slotBlock = llvm::BasicBlock::Create(rt.context, "slot", fn);
        auto* failBlock = llvm::BasicBlock::Create(rt.context, "fail", fn);
        rt.builder.CreateCondBr(hasRoom, slotBlock, failBlock);
        rt.builder.SetInsertPoint(slotBlock);
        rt.builder.CreateRet(rt.builder.CreateCall(slotFn, {arena, nowLen}));
        rt.builder.SetInsertPoint(failBlock);
        if (fallible) {
            rt.builder.CreateRet(nullPtr(rt));
        } else {
            rt.emitFatal("fatal: Arena memory allocation failed.\n");
        }
    };
    defineReserve("claw.runtime.arena.reserve", false);
    defineReserve("claw.runtime.arena.try_reserve", true);
    { // arena.commit(ptr): len += 1 after the payload store.
        auto* fn = rt.defineRuntime("claw.runtime.arena.commit", rt.voidTy, {rt.ptrTy});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* arena = fn->getArg(0);
        storeField(arena, 1, rt.builder.CreateAdd(loadField(arena, 1), i64(rt, 1)));
        rt.builder.CreateRetVoid();
    }
    { // arena.slot(ptr, index): unchecked slot address.
        auto* fn = rt.defineRuntime(
            "claw.runtime.arena.slot", rt.ptrTy, {rt.ptrTy, rt.i64Ty});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateRet(
            rt.builder.CreateCall(slotFn, {fn->getArg(0), fn->getArg(1)}));
    }
    { // arena.reset(ptr): payloads already dropped by codegen glue.
        auto* fn = rt.defineRuntime("claw.runtime.arena.reset", rt.voidTy, {rt.ptrTy});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* arena = fn->getArg(0);
        storeField(arena, 1, i64(rt, 0));
        storeField(arena, 3, rt.builder.CreateAdd(loadField(arena, 3), i64(rt, 1)));
        rt.builder.CreateRetVoid();
    }
    { // arena.check(ptr, index, generation, tag, debug) -> slot:
      // debug panics on foreign/stale id (English), release keeps
      // only the bounds check. The stale and bounds paths print
      // one combined message: debug proves the generation stale
      // (the index may still be in bounds after a refill), release
      // proves only the index out of bounds (the cause may be a
      // stale or foreign id), so neither mode may claim the other
      // mode's cause. The disjunction is true on both paths.
        auto* fn = rt.defineRuntime(
            "claw.runtime.arena.check", rt.ptrTy,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty, rt.i64Ty});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* debugChecks = llvm::BasicBlock::Create(rt.context, "debug", fn);
        auto* foreign = llvm::BasicBlock::Create(rt.context, "foreign", fn);
        auto* generationCheck = llvm::BasicBlock::Create(rt.context, "generation", fn);
        auto* stale = llvm::BasicBlock::Create(rt.context, "stale", fn);
        auto* bounds = llvm::BasicBlock::Create(rt.context, "bounds", fn);
        auto* outOfBounds = llvm::BasicBlock::Create(rt.context, "out.of.bounds", fn);
        auto* ok = llvm::BasicBlock::Create(rt.context, "ok", fn);
        auto* arena = fn->getArg(0);
        rt.builder.SetInsertPoint(entry);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpNE(fn->getArg(4), i64(rt, 0)), debugChecks, bounds);
        rt.builder.SetInsertPoint(debugChecks);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpNE(fn->getArg(3), loadField(arena, 4)),
            foreign, generationCheck);
        rt.builder.SetInsertPoint(foreign);
        rt.emitFatal("panic: arena id belongs to a different arena\n");
        rt.builder.SetInsertPoint(generationCheck);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpNE(fn->getArg(2), loadField(arena, 3)), stale, bounds);
        rt.builder.SetInsertPoint(stale);
        rt.emitFatal(kArenaInvalidIdPanic);
        rt.builder.SetInsertPoint(bounds);
        auto* index = fn->getArg(1);
        auto* inBounds = rt.builder.CreateAnd(
            rt.builder.CreateICmpSGE(index, i64(rt, 0)),
            rt.builder.CreateICmpSLT(index, loadField(arena, 1)));
        rt.builder.CreateCondBr(inBounds, ok, outOfBounds);
        rt.builder.SetInsertPoint(outOfBounds);
        rt.emitFatal(kArenaInvalidIdPanic);
        rt.builder.SetInsertPoint(ok);
        rt.builder.CreateRet(rt.builder.CreateCall(slotFn, {arena, index}));
    }
    { // arena.try_check(ptr, index, generation, tag) -> i64:
      // 0 ok, 1 StaleId, 2 ForeignId, 3 OutOfBounds; never panics,
      // tag+generation checked in every profile.
        auto* fn = rt.defineRuntime(
            "claw.runtime.arena.try_check", rt.i64Ty,
            {rt.ptrTy, rt.i64Ty, rt.i64Ty, rt.i64Ty});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* foreign = llvm::BasicBlock::Create(rt.context, "foreign", fn);
        auto* generationCheck = llvm::BasicBlock::Create(rt.context, "generation", fn);
        auto* stale = llvm::BasicBlock::Create(rt.context, "stale", fn);
        auto* bounds = llvm::BasicBlock::Create(rt.context, "bounds", fn);
        auto* outOfBounds = llvm::BasicBlock::Create(rt.context, "out.of.bounds", fn);
        auto* ok = llvm::BasicBlock::Create(rt.context, "ok", fn);
        auto* arena = fn->getArg(0);
        rt.builder.SetInsertPoint(entry);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpNE(fn->getArg(3), loadField(arena, 4)),
            foreign, generationCheck);
        rt.builder.SetInsertPoint(foreign);
        rt.builder.CreateRet(i64(rt, 2));
        rt.builder.SetInsertPoint(generationCheck);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpNE(fn->getArg(2), loadField(arena, 3)), stale, bounds);
        rt.builder.SetInsertPoint(stale);
        rt.builder.CreateRet(i64(rt, 1));
        rt.builder.SetInsertPoint(bounds);
        auto* index = fn->getArg(1);
        auto* inBounds = rt.builder.CreateAnd(
            rt.builder.CreateICmpSGE(index, i64(rt, 0)),
            rt.builder.CreateICmpSLT(index, loadField(arena, 1)));
        rt.builder.CreateCondBr(inBounds, ok, outOfBounds);
        rt.builder.SetInsertPoint(outOfBounds);
        rt.builder.CreateRet(i64(rt, 3));
        rt.builder.SetInsertPoint(ok);
        rt.builder.CreateRet(i64(rt, 0));
    }

    // Pool[T, N] (Arena revision): storage is inline in the owner
    // value, so the runtime only mints identity tags and reports
    // the fatal paths. Tags come from the same counter as Arena[T]
    // so an Id[T] issued by either profile is foreign to the other.
    { // pool.next_tag() -> i64: unique per pool for the process.
        auto* fn = rt.defineRuntime("claw.runtime.pool.next_tag", rt.i64Ty, {});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        auto* tag = rt.builder.CreateAtomicRMW(
            llvm::AtomicRMWInst::Add, arenaNextTag, i64(rt, 1),
            llvm::MaybeAlign(8), llvm::AtomicOrdering::SequentiallyConsistent);
        rt.builder.CreateRet(tag);
    }
    const auto definePoolFatal = [&](const char* name, const char* message) {
        auto* fn = rt.defineRuntime(name, rt.voidTy, {});
        fn->addFnAttr(llvm::Attribute::NoReturn);
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.emitFatal(message);
    };
    // alloc on a full pool aborts like Arena OOM (pool-full is OOM);
    // try_alloc reports None instead and never reaches this.
    definePoolFatal(
        "claw.runtime.pool.full",
        "fatal: Pool is full; `alloc` cannot store another value. "
        "Use `try_alloc` to handle a full pool, or `reset()` first.\n");
    // get/get_mut debug panic on a foreign id, mirroring
    // arena.check wording.
    definePoolFatal(
        "claw.runtime.pool.panic_foreign",
        "panic: pool id belongs to a different pool\n");
    // Stale (debug generation check) and out-of-bounds (the only
    // check release keeps) share one defect and one combined
    // message, mirroring arena.check: debug proves staleness but
    // not bounds, release proves bounds but not staleness, so the
    // message states the disjunction and claims neither cause
    // alone. Panic/exit semantics are unchanged.
    definePoolFatal(
        "claw.runtime.pool.panic_invalid_id",
        "panic: pool id is invalid for this pool: it is stale "
        "(issued before the last `reset()`), belongs to a "
        "different pool, or is out of bounds; use `try_get` or "
        "`try_get_mut` to handle an invalid id\n");
    // Static take (ratified design decision): exclusive access is claimed
    // exactly once per program; a second take() panics in every
    // mode, like a stale id in debug.
    definePoolFatal(
        "claw.runtime.static.take_twice",
        "panic: static value was already taken; `take()` may be "
        "called only once\n");
}

} // namespace claw::native::runtime::detail
