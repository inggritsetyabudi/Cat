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
// Set/Map/Queue share the header since 2026-12-24). The buffer header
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
}

} // namespace claw::native::runtime::detail
