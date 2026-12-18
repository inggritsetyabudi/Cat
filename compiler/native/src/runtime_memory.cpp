#include "native/src/runtime_ir_internal.h"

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

    // Arena: header {start, current, end, next} plus payload in one malloc.
    auto* allocateBlock = rt.defineInternal(
        "claw.runtime.internal.arena_allocate_block", rt.ptrTy, {rt.i64Ty});
    {
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", allocateBlock);
        auto* overflow = llvm::BasicBlock::Create(rt.context, "overflow", allocateBlock);
        auto* sized = llvm::BasicBlock::Create(rt.context, "sized", allocateBlock);
        rt.builder.SetInsertPoint(entry);
        auto* minSize = allocateBlock->getArg(0);
        auto* request = rt.builder.CreateSelect(
            rt.builder.CreateICmpSGT(minSize, i64(rt, 65536)), minSize, i64(rt, 65536));
        // Header is 32 bytes; reject requests that would wrap the total.
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(request, i64(rt, INT64_MAX - 32)), overflow, sized);
        rt.builder.SetInsertPoint(overflow);
        rt.emitFatal("fatal: Arena memory allocation failed.\n");
        rt.builder.SetInsertPoint(sized);
        auto* block = mallocOrFatal(rt, allocateBlock,
                                    rt.builder.CreateAdd(request, i64(rt, 32)),
                                    "fatal: Arena memory allocation failed.\n");
        auto* start = rt.builder.CreateInBoundsGEP(rt.i8Ty, block, {i64(rt, 32)});
        auto* end = rt.builder.CreateInBoundsGEP(rt.i8Ty, start, {request});
        rt.builder.CreateStore(start, fieldPtr(rt, block, 0));
        rt.builder.CreateStore(start, fieldPtr(rt, block, 1));
        rt.builder.CreateStore(end, fieldPtr(rt, block, 2));
        rt.builder.CreateStore(nullPtr(rt), fieldPtr(rt, block, 3));
        rt.builder.CreateRet(block);
    }
    { // arena.new()
        auto* fn = rt.defineRuntime("claw.runtime.arena.new", rt.ptrTy, {});
        rt.builder.SetInsertPoint(llvm::BasicBlock::Create(rt.context, "entry", fn));
        rt.builder.CreateRet(rt.builder.CreateCall(allocateBlock, {i64(rt, 65536)}));
    }
    { // arena.free(ptr): free the whole block chain.
        auto* fn = rt.defineRuntime("claw.runtime.arena.free", rt.voidTy, {rt.ptrTy});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* loop = llvm::BasicBlock::Create(rt.context, "loop", fn);
        auto* body = llvm::BasicBlock::Create(rt.context, "body", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.SetInsertPoint(entry);
        auto* current = rt.builder.CreateAlloca(rt.ptrTy, nullptr, "current");
        rt.builder.CreateStore(fn->getArg(0), current);
        rt.builder.CreateBr(loop);
        rt.builder.SetInsertPoint(loop);
        auto* block = rt.builder.CreateLoad(rt.ptrTy, current);
        rt.builder.CreateCondBr(rt.builder.CreateICmpNE(block, nullPtr(rt)), body, done);
        rt.builder.SetInsertPoint(body);
        auto* next = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, block, 3));
        rt.builder.CreateCall(rt.freeFn, {block});
        rt.builder.CreateStore(next, current);
        rt.builder.CreateBr(loop);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }
    { // arena.reset(ptr): rewind every block to its start.
        auto* fn = rt.defineRuntime("claw.runtime.arena.reset", rt.voidTy, {rt.ptrTy});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* loop = llvm::BasicBlock::Create(rt.context, "loop", fn);
        auto* body = llvm::BasicBlock::Create(rt.context, "body", fn);
        auto* done = llvm::BasicBlock::Create(rt.context, "done", fn);
        rt.builder.SetInsertPoint(entry);
        auto* current = rt.builder.CreateAlloca(rt.ptrTy, nullptr, "current");
        rt.builder.CreateStore(fn->getArg(0), current);
        rt.builder.CreateBr(loop);
        rt.builder.SetInsertPoint(loop);
        auto* block = rt.builder.CreateLoad(rt.ptrTy, current);
        rt.builder.CreateCondBr(rt.builder.CreateICmpNE(block, nullPtr(rt)), body, done);
        rt.builder.SetInsertPoint(body);
        auto* start = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, block, 0));
        rt.builder.CreateStore(start, fieldPtr(rt, block, 1));
        auto* next = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, block, 3));
        rt.builder.CreateStore(next, current);
        rt.builder.CreateBr(loop);
        rt.builder.SetInsertPoint(done);
        rt.builder.CreateRetVoid();
    }
    { // arena.alloc(arena, size, alignment): first-fit over the chain,
      // then a fresh block linked at the tail. Sizes are clamped to >= 1;
      // padding/size overflow is fatal instead of wrapping.
        auto* fn = rt.defineRuntime("claw.runtime.arena.alloc", rt.ptrTy,
                                    {rt.ptrTy, rt.i64Ty, rt.i64Ty});
        auto* entry = llvm::BasicBlock::Create(rt.context, "entry", fn);
        auto* search = llvm::BasicBlock::Create(rt.context, "search", fn);
        auto* fits = llvm::BasicBlock::Create(rt.context, "fits", fn);
        auto* advance = llvm::BasicBlock::Create(rt.context, "advance", fn);
        auto* grow = llvm::BasicBlock::Create(rt.context, "grow", fn);
        auto* growOverflow = llvm::BasicBlock::Create(rt.context, "grow.overflow", fn);
        auto* growSized = llvm::BasicBlock::Create(rt.context, "grow.sized", fn);
        rt.builder.SetInsertPoint(entry);
        auto* sizeSlot = rt.builder.CreateAlloca(rt.i64Ty, nullptr, "size");
        auto* alignSlot = rt.builder.CreateAlloca(rt.i64Ty, nullptr, "alignment");
        auto* currentSlot = rt.builder.CreateAlloca(rt.ptrTy, nullptr, "current");
        rt.builder.CreateStore(
            rt.builder.CreateSelect(rt.builder.CreateICmpSLE(fn->getArg(1), i64(rt, 0)),
                                    i64(rt, 1), fn->getArg(1)),
            sizeSlot);
        rt.builder.CreateStore(
            rt.builder.CreateSelect(rt.builder.CreateICmpSLE(fn->getArg(2), i64(rt, 0)),
                                    i64(rt, 1), fn->getArg(2)),
            alignSlot);
        rt.builder.CreateStore(fn->getArg(0), currentSlot);
        rt.builder.CreateBr(search);

        rt.builder.SetInsertPoint(search);
        auto* block = rt.builder.CreateLoad(rt.ptrTy, currentSlot);
        auto* size = rt.builder.CreateLoad(rt.i64Ty, sizeSlot);
        auto* alignment = rt.builder.CreateLoad(rt.i64Ty, alignSlot);
        auto* cursor = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, block, 1));
        auto* end = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, block, 2));
        auto* cursorAddr = rt.builder.CreatePtrToInt(cursor, rt.i64Ty);
        auto* offset = rt.builder.CreateURem(cursorAddr, alignment);
        auto* padding = rt.builder.CreateSelect(
            rt.builder.CreateICmpEQ(offset, i64(rt, 0)), i64(rt, 0),
            rt.builder.CreateSub(alignment, offset));
        auto* available = rt.builder.CreateSub(
            rt.builder.CreatePtrToInt(end, rt.i64Ty), cursorAddr);
        // padding < alignment and size >= 1; a wrapped need is negative
        // and cannot fit, so oversized requests fall through to grow,
        // where the checked size+alignment rejects them.
        auto* need = rt.builder.CreateAdd(padding, size);
        auto* fitsHere = rt.builder.CreateAnd(
            rt.builder.CreateICmpSGE(need, i64(rt, 0)),
            rt.builder.CreateICmpSGE(available, need));
        rt.builder.CreateCondBr(fitsHere, fits, advance);

        rt.builder.SetInsertPoint(fits);
        auto* result = rt.builder.CreateInBoundsGEP(rt.i8Ty, cursor, {padding});
        rt.builder.CreateStore(rt.builder.CreateInBoundsGEP(rt.i8Ty, result, {size}),
                               fieldPtr(rt, block, 1));
        rt.builder.CreateRet(result);

        rt.builder.SetInsertPoint(advance);
        auto* next = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, block, 3));
        auto* hasNext = rt.builder.CreateICmpNE(next, nullPtr(rt));
        auto* move = llvm::BasicBlock::Create(rt.context, "move", fn);
        rt.builder.CreateCondBr(hasNext, move, grow);
        rt.builder.SetInsertPoint(move);
        rt.builder.CreateStore(next, currentSlot);
        rt.builder.CreateBr(search);

        rt.builder.SetInsertPoint(grow);
        // block is the tail here.
        auto* growSize = rt.builder.CreateLoad(rt.i64Ty, sizeSlot);
        auto* growAlign = rt.builder.CreateLoad(rt.i64Ty, alignSlot);
        rt.builder.CreateCondBr(
            rt.builder.CreateICmpSGT(growSize, rt.builder.CreateSub(i64(rt, INT64_MAX), growAlign)),
            growOverflow, growSized);
        rt.builder.SetInsertPoint(growOverflow);
        rt.emitFatal("fatal: Arena memory allocation failed.\n");
        rt.builder.SetInsertPoint(growSized);
        auto* fresh = rt.builder.CreateCall(
            allocateBlock, {rt.builder.CreateAdd(growSize, growAlign)});
        rt.builder.CreateStore(fresh, fieldPtr(rt, block, 3));
        auto* freshCursor = rt.builder.CreateLoad(rt.ptrTy, fieldPtr(rt, fresh, 1));
        auto* freshOffset = rt.builder.CreateURem(
            rt.builder.CreatePtrToInt(freshCursor, rt.i64Ty), growAlign);
        auto* freshPadding = rt.builder.CreateSelect(
            rt.builder.CreateICmpEQ(freshOffset, i64(rt, 0)), i64(rt, 0),
            rt.builder.CreateSub(growAlign, freshOffset));
        auto* freshResult = rt.builder.CreateInBoundsGEP(rt.i8Ty, freshCursor, {freshPadding});
        rt.builder.CreateStore(
            rt.builder.CreateInBoundsGEP(rt.i8Ty, freshResult, {growSize}),
            fieldPtr(rt, fresh, 1));
        rt.builder.CreateRet(freshResult);
    }
}

} // namespace claw::native::runtime::detail
